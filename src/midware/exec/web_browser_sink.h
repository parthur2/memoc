// midware/web_browser_sink.h —— 内置浏览器（窗口层）与 midware 之间的薄接缝
#pragma once

#include <functional>
#include <string>

namespace midware {

// 内置浏览器命令的结果：json = 成功时的状态 JSON；err 非空 = 失败原因。
struct WebBrowserCmdResult {
    bool ok = false;
    std::string json;
    std::string err;
};

// 窗口层注册内置浏览器的实现。cmd 取值：
//   web_open{url,tabId,x,y,w,h} / web_switch{tabId,x,y,w,h} / web_close{ids,active} /
//   web_load{url,tabId} / web_nav{action,tabId} / web_rect{x,y,w,h} / web_hide{} / web_state{}。
// 🔴 没有「用系统浏览器打开」的通道 ⇒ 内置浏览器的链接只在程序内开 tab。
void SetWebBrowserSink(std::function<WebBrowserCmdResult(const std::string& cmd,
                                                           const std::string& args_json)> f);

// 触发入口 —— bridge_dispatch.cpp 的 web_* RPC 调这里。
// 未注册 sink 时返回 ok:false + err=not_implemented。
WebBrowserCmdResult NotifyWebBrowser(const std::string& cmd, const std::string& args_json);

} // namespace midware
