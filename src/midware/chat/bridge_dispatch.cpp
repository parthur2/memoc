// midware/bridge_dispatch.cpp —— js_bridge 主分发器与 D50 窗体控制命令（min/max/close/start_drag）。
// 主分发器按顺序试 5 个子分发器（窗体 / 进程 / 解释器 / chat / 项目），回包统一注入 sessionId 后
// 走 ExecuteJavaScript 推给前端；子分发器只产纯 JSON 片段。chat 类实现在 bridge_chat_cmds.cpp。
#include "../_util/midware.h"
#include "../exec/desktop_shell.h"   // D50：NotifyWindowMinimize / MaximizeOrRestore / Close / StartDrag
#include "../exec/web_browser_sink.h" // 内置浏览器命令的窗口层出口
#include "../_util/midware_internal.h"  // dispatch*Cmd + InjectSessionId
#include "../_util/web_browser_registry.h"  // 内置浏览器来源校验
#include "../_util/text_truncate.h"    // truncateUtf8 —— 注入观测日志的 UTF-8 安全截断
#include "../project/project_bridge_async.h"  // 重读命令的后台化通道

#include <cstdio>
#include <cstdlib>
#include <string>

namespace midware {

// 失败回包（含可选 reason），与 project_bridge.cpp::errRes 同形；只转义 " \ 与控制字符。
static std::string windowErrRes(const std::string& msg, int reqId, const std::string& reason = std::string()) {
    auto esc = [](const std::string& s) {
        std::string r;
        r.reserve(s.size() + 8);
        for (char c : s) {
            switch (c) {
                case '"':  r += "\\\""; break;
                case '\\': r += "\\\\"; break;
                case '\n': r += "\\n";  break;
                case '\r': r += "\\r";  break;
                case '\t': r += "\\t";  break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) {
                        char buf[8]; std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        r += buf;
                    } else {
                        r += c;
                    }
            }
        }
        return r;
    };
    std::string out = "{\"ok\":false,\"reqId\":";
    out += std::to_string(reqId);
    out += ",\"msg\":\"";
    out += esc(msg);
    out += "\"";
    if (!reason.empty()) {
        out += ",\"reason\":\"";
        out += esc(reason);
        out += "\"";
    }
    out += "}";
    return out;
}

// 撤掉玻璃（D50）+ 自绘 AppBar 标题栏 —— 由 React AppBar 触发：
//   min/max/close 走各自 sink；拖动（D58 方案D）是 mousedown **一次性** start_drag，
//   C++ sink 转入系统 SC_MOVE 模态循环（见 desktop_shell.h）。
// 命令名：min_window / max_window / close_window / start_drag。
//   一切非 win32 平台（Linux/macOS）或 sink 未注册：回 ok:false + reason=not_implemented
//   —— 前端已 try/catch，不至于把整个 app 弄崩。
// 单一进程单窗体（memoc 是的）—— 4 条都走 "__global__" 哨兵，与其它 IPC 一样。

// D66：成功回包必须带 reqId（前端 callGlobalBridge 按 reqId 登记 8s pending，
//   缺 reqId 会 8s 超时）。
static bool handleMinWindow(int reqId, std::string& result) {
    if (!NotifyWindowMinimize()) {
        result = windowErrRes("min_window: 窗口层未注册 sink", reqId, "not_implemented");
        return true;
    }
    result = R"({"ok":true,"reqId":)" + std::to_string(reqId) + R"(,"action":"min"})";
    return true;
}
static bool handleMaxWindow(int reqId, std::string& result) {
    if (!NotifyWindowMaximizeOrRestore()) {
        result = windowErrRes("max_window: 窗口层未注册 sink", reqId, "not_implemented");
        return true;
    }
    result = R"({"ok":true,"reqId":)" + std::to_string(reqId) + R"(,"action":"max"})";
    return true;
}
static bool handleCloseWindow(int reqId, std::string& result) {
    if (!NotifyWindowClose()) {
        result = windowErrRes("close_window: 窗口层未注册 sink", reqId, "not_implemented");
        return true;
    }
    result = R"({"ok":true,"reqId":)" + std::to_string(reqId) + R"(,"action":"close"})";
    return true;
}
// 隐藏到托盘：主窗隐藏 + 通知区留图标（进程继续跑；关闭按钮逻辑不变，仍是真退出）。
static bool handleHideWindow(int reqId, std::string& result) {
    if (!NotifyWindowHideToTray()) {
        result = windowErrRes("hide_window: 窗口层未注册 sink", reqId, "not_implemented");
        return true;
    }
    result = R"({"ok":true,"reqId":)" + std::to_string(reqId) + R"(,"action":"hide_to_tray"})";
    return true;
}
    // D58 方案D：一次性 —— 前端报"用户在拖拽区按下了左键"及其**按下点屏幕坐标**，
    //   移动全权交给系统 SC_MOVE 循环（sink 实现见 webview_window.cpp）。
    //   x/y 解析沿用旧 drag_window 的 key-value 入口（不引 json_mini.h）；
static bool handleStartDrag(const std::string& argsJson, int reqId, std::string& result) {
    long long sx = 0, sy = 0;
    auto readNum = [&](const std::string& key, long long& out) {
        std::string pat = "\"" + key + "\":";
        size_t p = argsJson.find(pat);
        if (p == std::string::npos) return;
        p += pat.size();
        while (p < argsJson.size() && (argsJson[p] == ' ' || argsJson[p] == '\t')) ++p;
        out = atoll(argsJson.c_str() + p);
    };
    readNum("x", sx);
    readNum("y", sy);
    if (!NotifyWindowStartDrag((int)sx, (int)sy)) {
        result = windowErrRes("start_drag: 窗口层未注册 sink", reqId, "not_implemented");
        return true;
    }
    result = R"({"ok":true,"reqId":)" + std::to_string(reqId) + R"(,"action":"start_drag"})";
    return true;
}

// 内置浏览器命令（web_*）—— 转发到窗口层 sink。
// 🔴 这里**没有**「用系统浏览器打开」的通道 ⇒ 内置浏览器的链接不可能逃到程序外。
// 参数：cmd / argsJson / reqId。返回 true = 已处理（回包写进 result）。
static bool handleWebBrowserCmd(const std::string& cmd, const std::string& argsJson,
                                int reqId, std::string& result) {
    WebBrowserCmdResult r = NotifyWebBrowser(cmd, argsJson);
    if (!r.ok) {
        const std::string reason = r.err.empty() ? std::string("failed") : r.err;
        result = windowErrRes("内置浏览器命令失败: " + reason, reqId, reason);
        return true;
    }
    // r.json 已是 {"ok":true,...} 片段 ⇒ 把 reqId 插进去（前端按 reqId 路由 pending）。
    const size_t p = r.json.rfind('}');
    if (p == std::string::npos) {
        result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) + "}";
        return true;
    }
    std::string out = r.json.substr(0, p);
    if (out.size() > 1) out += ",";
    out += "\"reqId\":" + std::to_string(reqId);
    out += r.json.substr(p);
    result = out;
    return true;
}

// 窗体控制类 cmd 入口：4 个 helper（前置要求：单窗体进程）。
bool dispatchWindowCmd(const std::string& cmd,
                       const std::string& argsJson,
                       int reqId,
                       std::string& result) {
    if (cmd == "min_window")   { handleMinWindow(reqId, result); return true; }
    if (cmd == "max_window")   { handleMaxWindow(reqId, result); return true; }
    if (cmd == "close_window") { handleCloseWindow(reqId, result); return true; }
    if (cmd == "hide_window") { handleHideWindow(reqId, result); return true; }
    if (cmd == "start_drag")   { handleStartDrag(argsJson, reqId, result); return true; }
    if (cmd == "web_open" || cmd == "web_switch" || cmd == "web_close" || cmd == "web_load" ||
        cmd == "web_nav" || cmd == "web_rect" || cmd == "web_hide" || cmd == "web_state") {
        handleWebBrowserCmd(cmd, argsJson, reqId, result);
        return true;
    }
    return false;
}

// 一条 js_bridge 命令的路由与回包（回包统一走 window.onCppResult）。
// 参数：cmd/argsJson/sessionId/reqId = 命令与定位信息；msg/browser/frame = 桥上下文。
static void handleBridgeCmd(const std::string& cmd, const std::string& argsJson,
                            const std::string& sessionId, int reqId,
                            CefRefPtr<CefProcessMessage> msg, CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame) {
    std::string result;
    // 🔴 内置浏览器（浏览外部网页）的页面也拿到了 window.cppBridge ⇒
    //    在**来源 browser** 上把关：来自内置浏览器的命令一律拒绝，
    //    免得被打开的外部网页能调 memoc 的能力（命令执行 / 文件读写等）。
    if (IsWebBrowserId((int)browser->GetIdentifier())) {
        result = windowErrRes("内置浏览器页面无权调用 memoc 命令", reqId, "forbidden");
    } else if (IsAsyncReadCmd(cmd)) {
        // 🔴 重读命令（切会话 / 切日志消息）走后台池：DB 读 + JSON 拼装不再占 UI 线程
        //    ⇒ 主程序不卡（延迟可以有）。这里**不回包**：回包由后台线程跑完后自己投回
        //    UI 线程，前端按 reqId settle pending。
        DispatchAsyncRead(cmd, argsJson, sessionId, reqId, frame);
        return;
    } else if (!dispatchWindowCmd(cmd, argsJson, reqId, result) &&
               !dispatchProcControlCmd(cmd, msg, frame, sessionId, result) &&
               !dispatchInterpreterCmd(cmd, msg, frame, sessionId, result) &&
               !dispatchChatSessionCmd(cmd, msg, frame, sessionId, reqId, result) &&
               !dispatchProjectCmd(cmd, msg, sessionId, reqId, result)) {
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"unknown cmd: " + cmd + "\",\"reason\":\"unknown_cmd\"}";
    }
    if (result.empty()) {
        WriteErrorLog("bridge handler returned empty result cmd=%s (D66 guard)", cmd.c_str());
        result = "{\"ok\":false,\"reqId\":" + std::to_string(reqId) +
                 ",\"msg\":\"handler returned empty result: " + cmd + "\"}";
    }
    const std::string finalObj = InjectSessionId(sessionId, result);
    Log("bridge inject cmd=%s finalObj=%s", cmd.c_str(),
        midware::detail::truncateUtf8(finalObj, 600, "D59").c_str());
    const std::string js = "window.onCppResult && window.onCppResult(" + finalObj + ")";
    frame->ExecuteJavaScript(js, frame->GetURL(), 0);
}

// 主分发器：try 5 个子分发器；未知命令、空回包、异常三条路径都必须带 reqId 回包
// （缺 reqId 时前端 onCppResult 路由不到 pending，会挂满 8s 超时且丢掉真实原因）。
bool BridgeClient::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
    CefProcessId, CefRefPtr<CefProcessMessage> msg) {
    if (msg->GetName() != "js_bridge") return false;
    const std::string cmd = msg->GetArgumentList()->GetString(1).ToString();
    const std::string sessionId = msg->GetArgumentList()->GetString(5).ToString();
    const std::string argsJson = msg->GetArgumentList()->GetString(2).ToString();
    const int reqId = atoi(msg->GetArgumentList()->GetString(4).ToString().c_str());
    Log("js_bridge cmd=%s sessionId=%s", cmd.c_str(), sessionId.c_str());
    try {
        handleBridgeCmd(cmd, argsJson, sessionId, reqId, msg, browser, frame);
    } catch (const std::exception& e) {
        WriteErrorLog("bridge exception: %s cmd=%s sid=%s", e.what(), cmd.c_str(), sessionId.c_str());
        const std::string errObj = InjectSessionId(sessionId, "{\"ok\":false,\"msg\":\"bridge error\"}");
        frame->ExecuteJavaScript("window.onCppResult && window.onCppResult(" + errObj + ")", frame->GetURL(), 0);
    } catch (...) {
        WriteErrorLog("bridge unknown exception cmd=%s sid=%s", cmd.c_str(), sessionId.c_str());
        const std::string errObj = InjectSessionId(sessionId, "{\"ok\":false,\"msg\":\"bridge error\"}");
        frame->ExecuteJavaScript("window.onCppResult && window.onCppResult(" + errObj + ")", frame->GetURL(), 0);
    }
    return true;
}

} // namespace midware
