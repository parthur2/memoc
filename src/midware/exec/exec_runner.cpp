// exec_runner.cpp — 一次性 + 长驻解释器执行器 + 原生进程树枚举
#include "../_util/midware.h"
#include "../_util/midware_internal.h"   // ExecResultTask
#include "../_util/midware_runtime.h"    // runtimeManager()（python/node 可执行文件解析）
#include "../_util/text_truncate.h"       // detail::truncateUtf8（外部输入进日志前截断）
#include "../runtime/runtime_manager.h"   // activeBin()（当前激活版本的可执行文件）
#include "../utils/process.h"
#include "../utils/procgroup_util.h"
#include "../utils/support/text_util.h"
#include "../utils/support/thread_guard.h"
#include "include/cef_task.h"

#include <chrono>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
// _beginthreadex 来自 libcmt.lib，由 <process.h> 声明。
// 本 TU 用 std::thread (ExecPersistReader 后台读 stdout)，显式 include 让 MSVC 14.50/SDK 10.0.26100
// <thread> 内部需要的 _beginthreadex 符号得到声明。
#include <process.h>
#pragma comment(lib, "psapi.lib")
#else
#include <unistd.h>
#include <signal.h>
#endif

namespace midware {

// ==================== 运行时可执行文件解析 ====================
// node / python 一律走 RuntimeManager 的激活版本（可在「语言与版本」里切换）。
// 没有可用运行时时给明确报错，不静默回落到系统安装 —— 回落到系统会让用户以为
// 切了版本其实没切，且 python 硬编码路径会写死当前用户（换机器直接坏）。
#ifdef _WIN32
/// 解析运行时可执行文件；空串 = 没有可用运行时。
static std::wstring runtimeExeOf(const std::string& lang) {
    const std::string bin = midware::runtimeManager().activeBin(lang);
    if (bin.empty()) return std::wstring();
    return memoc::util::utf8ToWide(bin);
}

/// 一次性执行：语言 → 可执行文件 + 参数；失败时 msg 非空。
static bool resolveOnceTarget(const std::string& lang, std::wstring* exe, std::wstring* args,
                              std::string* msg) {
    if (lang == "node") {
        *exe = runtimeExeOf("node");
        if (exe->empty()) { *msg = "没有可用的 Node 运行时（到「语言与版本」安装并启用）"; return false; }
        *args = L"-";
        return true;
    }
    if (lang == "python") {
        *exe = runtimeExeOf("python");
        if (exe->empty()) { *msg = "没有可用的 Python 运行时（到「语言与版本」安装并启用）"; return false; }
        *args = L"-u -X utf8 -";
        return true;
    }
    if (lang == "powershell") {
        *exe = L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
        *args = L"-NoProfile -Command -";
        return true;
    }
    *msg = "unknown lang: " + JsonEscape(lang);
    return false;
}

/// 长驻执行：语言 → 可执行文件 + 脚本参数；失败时 msg 非空。
static bool resolvePersistTarget(const std::string& lang, const std::wstring& exeDir,
                                 std::wstring* exe, std::wstring* args, std::string* msg) {
    if (lang == "node") {
        *exe = runtimeExeOf("node");
        if (exe->empty()) { *msg = "没有可用的 Node 运行时（到「语言与版本」安装并启用）"; return false; }
        *args = L"\"" + exeDir + L"\\exec.js\"";
        return true;
    }
    if (lang == "python") {
        *exe = runtimeExeOf("python");
        if (exe->empty()) { *msg = "没有可用的 Python 运行时（到「语言与版本」安装并启用）"; return false; }
        *args = L"-u -X utf8 \"" + exeDir + L"\\exec_py.py\"";
        return true;
    }
    if (lang == "powershell") {
        *exe = L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
        *args = L"-NoProfile -ExecutionPolicy Bypass -File \"" + exeDir + L"\\exec_ps.ps1\"";
        return true;
    }
    *msg = "unknown lang: " + JsonEscape(lang);
    return false;
}
#endif

// ==================== 一次性执行（stdin 传代码，收集 stdout） ====================
static int LangIndex(const std::string& lang) {
    if (lang == "python") return 1;
    if (lang == "powershell") return 2;
    return 0;
}
static const char* LangName(int i) {
    return i == 1 ? "python" : (i == 2 ? "powershell" : "node");
}

// ExecResultTask 由 midware_internal.h 暴露、定义在 chat_assemble_run.cpp，
// 这里不重复定义 —— 一份定义两处复用（一次性执行 / 长驻执行 / chat 事件回推 共用）。

struct ExecJob { std::string lang, code; int reqId; CefRefPtr<CefFrame> frame; };

// 前向声明（buildExecPersistJs 定义在 ExecPersistReader 之后；放 TU 上半部方便阅读）。
static std::string buildExecPersistJs(const std::string& line, int idx);

#ifdef _WIN32
static std::string DoExec(const std::string& lang, const std::string& code, int reqId) {
    std::string rq = "\"reqId\":" + std::to_string(reqId) + ",";
    std::wstring exe, args;
    std::string msg;
    if (!resolveOnceTarget(lang, &exe, &args, &msg)) {
        return "{" + rq + "\"ok\":false,\"msg\":\"" + JsonEscape(msg) + "\"}";
    }
    proc::StartOptions opt;
    opt.join_job = true;
    opt.with_pipes = true;
    opt.tag = "memoc.exec";
    proc::Proc p = proc::Start(exe, args, opt);
    if (!p.pid) {
        return "{" + rq + "\"ok\":false,\"msg\":\"start fail: " + JsonEscape(lang) + "\"}";
    }
    std::string payload = code;
    if (lang == "powershell")
        payload = "[Console]::OutputEncoding=[System.Text.Encoding]::UTF8; $OutputEncoding=[System.Text.Encoding]::UTF8;\n" + code;
    const char* ptr = payload.data(); size_t left = payload.size();
    while (left > 0) {
        DWORD n = 0;
        DWORD want = (DWORD)(left > 0x4000 ? 0x4000 : left);
        if (!WriteFile(p.hStdinW, ptr, want, &n, NULL) || n == 0) break;
        ptr += n; left -= n;
    }
    CloseHandle(p.hStdinW); p.hStdinW = NULL;
    std::string out;
    DWORD start = GetTickCount();
    for (;;) {
        std::string chunk;
        while (proc::ReadFrom(p, chunk, false)) out += chunk;
        if (WaitForSingleObject(p.hProcess, 0) == WAIT_OBJECT_0) break;
        if (GetTickCount() - start > 10000) break;
        Sleep(10);
    }
    std::string chunk; while (proc::ReadFrom(p, chunk, true, 100)) out += chunk;
    DWORD exitCode = 0; GetExitCodeProcess(p.hProcess, &exitCode);
    proc::Close(p);
    return "{" + rq + "\"ok\":true,\"output\":\"" + JsonEscape(out) +
           "\",\"exitCode\":" + std::to_string(exitCode) + "}";
}
#else
static std::string DoExec(const std::string& lang, const std::string& code, int reqId) {
    std::string rq = "\"reqId\":" + std::to_string(reqId) + ",";
    std::string exe, args;
    if (lang == "node") {
        exe = "node"; args = "-";
    } else if (lang == "python") {
        exe = "python3"; args = "-u -X utf8 -";
    } else if (lang == "powershell") {
        exe = "bash"; args = "-s";
    } else {
        return "{" + rq + "\"ok\":false,\"msg\":\"unknown lang: " + JsonEscape(lang) + "\"}";
    }
    proc::StartOptions opt;
    opt.join_job = true;
    opt.with_pipes = true;
    opt.tag = "memoc.exec";
    proc::Proc p = proc::Start(exe, args, opt);
    if (!p.pid) {
        return "{" + rq + "\"ok\":false,\"msg\":\"start fail: " + JsonEscape(lang) + "\"}";
    }
    proc::WriteTo(p, code);
    if (p.hStdinW) { close((int)(intptr_t)p.hStdinW); p.hStdinW = NULL; }
    std::string out;
    auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        std::string chunk;
        while (proc::ReadFrom(p, chunk, false)) out += chunk;
        if (kill((pid_t)p.pid, 0) != 0) break;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() > 10000) break;
        usleep(10 * 1000);
    }
    std::string chunk; while (proc::ReadFrom(p, chunk, true, 100)) out += chunk;
    long exitCode = p.exitCode;
    proc::Close(p);
    return "{" + rq + "\"ok\":true,\"output\":\"" + JsonEscape(out) +
           "\",\"exitCode\":" + std::to_string(exitCode) + "}";
}
#endif

#ifdef _WIN32
static DWORD WINAPI ExecWorker(LPVOID param) {
    std::unique_ptr<ExecJob> job(static_cast<ExecJob*>(param));
    // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
    memoc::util::thread_guard::Context gctx;
    gctx.module = "exec_run";
    gctx.detail = "reqId=" + std::to_string(job->reqId);
    memoc::util::thread_guard::run(gctx, [&]() {
        std::string result = DoExec(job->lang, job->code, job->reqId);
        std::string js = "window.onCppResult && window.onCppResult(" + result + ")";
        CefPostTask(TID_UI, new ExecResultTask(js, job->frame));
    }, [](const std::string& module, const std::string& what) {
        WriteErrorLog("[%s] 执行线程异常已兜住（进程未崩）: %s", module.c_str(), what.c_str());
    });
    return 0;
}
#else
static void ExecWorker(ExecJob* raw) {
    std::unique_ptr<ExecJob> job(raw);
    // 🔴 同 Windows 版：线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个进程崩。
    memoc::util::thread_guard::Context gctx;
    gctx.module = "exec_run";
    gctx.detail = "reqId=" + std::to_string(job->reqId);
    memoc::util::thread_guard::run(gctx, [&]() {
        std::string result = DoExec(job->lang, job->code, job->reqId);
        std::string js = "window.onCppResult && window.onCppResult(" + result + ")";
        CefPostTask(TID_UI, new ExecResultTask(js, job->frame));
    }, [](const std::string& module, const std::string& what) {
        WriteErrorLog("[%s] 执行线程异常已兜住（进程未崩）: %s", module.c_str(), what.c_str());
    });
}
#endif

// ==================== 原生进程树：Toolhelp32 枚举全部进程 ====================
#ifdef _WIN32
static std::string BuildProcTreeJson() {
    Log("proctree: begin snapshot");
    std::ostringstream j;
    j << "[";
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    bool first = true;
    size_t cnt = 0;
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (++cnt > 1500) break;
                int len = WideCharToMultiByte(CP_UTF8, 0, pe.szExeFile, -1, NULL, 0, NULL, NULL);
                std::string name(len > 1 ? len - 1 : 0, 0);
                if (len > 1) WideCharToMultiByte(CP_UTF8, 0, pe.szExeFile, -1, &name[0], len, NULL, NULL);
                if (!first) j << ","; first = false;
                j << "{\"pid\":" << pe.th32ProcessID << ",\"ppid\":" << pe.th32ParentProcessID
                  << ",\"name\":\"" << JsonEscape(name) << "\"}";
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    j << "]";
    Log("proctree: done n=%zu", cnt);
    return j.str();
}
#else
static std::string BuildProcTreeJson() { return "[]"; }
#endif

// ==================== 长驻执行器（三分类并发） ====================
struct PersistSess {
    proc::Proc p;
#ifdef _WIN32
    HANDLE thread = NULL;
#else
    std::thread thread;
#endif
    bool stop = false;
    CefRefPtr<CefFrame> frame;
};
static PersistSess g_persist[3];

// 长驻会话的读循环体（被 thread_guard 包裹调用）。
// 参数：idx = 长驻槽位下标；s = 对应会话。返回：读循环结束。
static void execPersistLoop(int idx, PersistSess& s) {
    std::string linebuf;
    while (!s.stop && s.p.pid) {
        std::string chunk;
        if (proc::ReadFrom(s.p, chunk, false)) {
            linebuf += chunk;
            for (;;) {
                size_t nl = linebuf.find('\n');
                if (nl == std::string::npos) break;
                std::string line = linebuf.substr(0, nl);
                linebuf.erase(0, nl + 1);
                if (line.empty()) continue;
                Log("ExecPersist[%d:%s] line: [%s]", idx, LangName(idx),
                    midware::detail::truncateUtf8(line, 400, "已截断").c_str());
                std::string js = buildExecPersistJs(line, idx);
                CefPostTask(TID_UI, new ExecResultTask(js, s.frame));
            }
        } else {
#ifdef _WIN32
            Sleep(10);
#else
            usleep(10 * 1000);
#endif
        }
    }
}

#ifdef _WIN32
static DWORD WINAPI ExecPersistReader(LPVOID param) {
    int idx = (int)(intptr_t)param;
#else
static void ExecPersistReader(int idx) {
#endif
    PersistSess& s = g_persist[idx];
    // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
    memoc::util::thread_guard::Context gctx;
    gctx.module = "exec_persist";
    gctx.detail = "slot=" + std::to_string(idx);
    memoc::util::thread_guard::run(gctx, [&]() { execPersistLoop(idx, s); },
        [](const std::string& module, const std::string& what) {
            WriteErrorLog("[%s] 长驻读取线程异常已兜住（进程未崩）: %s",
                          module.c_str(), what.c_str());
        });
#ifdef _WIN32
    return 0;
#endif
}

static std::string buildExecPersistJs(const std::string& line, int idx) {
    if (line[0] == '{' && line.find("\"id\"") != std::string::npos) {
        std::string id = JsonGet(line, "id");
        std::string ok = JsonGet(line, "ok");
        std::string out = JsonGet(line, ok == "true" ? "result" : "error");
        return std::string("window.onCppResult && window.onCppResult({\"lang\":\"") +
               LangName(idx) + "\",\"reqId\":" + (id.empty() ? "0" : id) +
               ",\"ok\":" + (ok.empty() ? "false" : ok) +
               ",\"output\":\"" + JsonEscape(out) + "\",\"exitCode\":" +
               (ok == "true" ? "0" : "1") + "})";
    }
    return std::string("window.onCppResult && window.onCppResult({\"lang\":\"") +
           LangName(idx) + "\",\"proc\":true,\"text\":\"" + JsonEscape(line) + "\"})";
}

static void stopPersistSess(PersistSess& s) {
    if (!s.p.pid) return;
    s.stop = true;
    proc::Terminate(s.p);
    proc::Close(s.p);
    s.p.pid = 0;
#ifdef _WIN32
    if (s.thread) {
        WaitForSingleObject(s.thread, 2000);
        CloseHandle(s.thread);
        s.thread = NULL;
    }
#else
    if (s.thread.joinable()) s.thread.join();
#endif
}

static bool handleExec(CefRefPtr<CefProcessMessage> msg, CefRefPtr<CefFrame> frame,
                       std::string& result) {
    auto args = msg->GetArgumentList();
    std::string lang = args->GetString(2).ToString();
    std::string code = args->GetString(3).ToString();
    int reqId = atoi(args->GetString(4).ToString().c_str());
    ExecJob* job = new ExecJob{ lang, code, reqId, frame };
#ifdef _WIN32
    // 🔴 线程句柄不 CloseHandle ⇒ 每跑一次 exec 就漏一个内核对象（进程的句柄表只涨不落）。
    //    句柄只是线程的引用计数，线程自己跑完 ⇒ 建完立刻关掉（要等它结束用 WaitForSingleObject）。
    HANDLE th = CreateThread(NULL, 0, ExecWorker, job, 0, NULL);
    if (th == NULL) delete job;
    else CloseHandle(th);
#else
    std::thread(ExecWorker, job).detach();
#endif
    result = "{\"ok\":true,\"started\":true,\"reqId\":" + std::to_string(reqId) + "}";
    return true;
}

static bool handleExecStart(CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame, std::string& result) {
    auto args = msg->GetArgumentList();
    std::string lang = args->GetString(2).ToString();
    int idx = LangIndex(lang);
    PersistSess& s = g_persist[idx];
    if (s.p.pid) stopPersistSess(s);
#ifdef _WIN32
    std::wstring exe, argsStr; std::wstring exeDir = GetExeDir();
    std::string errMsg;
    if (!resolvePersistTarget(lang, exeDir, &exe, &argsStr, &errMsg)) {
        result = "{\"ok\":false,\"lang\":\"" + JsonEscape(lang) + "\",\"msg\":\"" + JsonEscape(errMsg) + "\"}";
        return true;
    }
#else
    std::string exe, argsStr; std::string exeDir = DirU8();
    if (lang == "node") {
        exe = "node"; argsStr = "\"" + exeDir + "exec.js\"";
    } else if (lang == "python") {
        exe = "python3"; argsStr = "-u \"" + exeDir + "exec_py.py\"";
    } else if (lang == "powershell") {
        exe = "bash"; argsStr = "\"" + exeDir + "exec_bash.sh\"";
    }
#endif
    proc::StartOptions sopt;
    sopt.join_job = true;
    sopt.with_pipes = true;
    sopt.tag = "memoc.exec";
    s.p = proc::Start(exe, argsStr, sopt);
    if (s.p.pid) {
        s.stop = false;
        s.frame = frame;
#ifdef _WIN32
        s.thread = CreateThread(NULL, 0, ExecPersistReader, (LPVOID)(intptr_t)idx, 0, NULL);
#else
        s.thread = std::thread(ExecPersistReader, idx);
#endif
        result = "{\"ok\":true,\"lang\":\"" + lang + "\",\"msg\":\"长驻 " + lang + " 已启动 pid=" +
                 std::to_string(s.p.pid) + "\"}";
    } else {
        result = "{\"ok\":false,\"lang\":\"" + lang + "\",\"msg\":\"长驻 " + lang + " 启动失败\"}";
    }
    return true;
}

static bool handleExecSend(CefRefPtr<CefProcessMessage> msg, std::string& result) {
    auto args = msg->GetArgumentList();
    std::string lang = args->GetString(2).ToString();
    std::string code = args->GetString(3).ToString();
    int reqId = atoi(args->GetString(4).ToString().c_str());
    PersistSess& s = g_persist[LangIndex(lang)];
    if (!s.p.pid) {
        result = "{\"ok\":false,\"lang\":\"" + lang + "\",\"msg\":\"长驻 " + lang + " 未启动\"}";
        return true;
    }
    std::string payload = "{\"id\":" + std::to_string(reqId) +
                          ",\"code\":\"" + JsonEscape(code) + "\"}\n";
#ifdef _WIN32
    const char* ptr = payload.data(); DWORD left = (DWORD)payload.size();
    while (left > 0) {
        DWORD n = 0;
        DWORD want = left > 0x4000 ? 0x4000 : left;
        if (!WriteFile(s.p.hStdinW, ptr, want, &n, NULL) || n == 0) break;
        ptr += n; left -= n;
    }
#else
    proc::WriteTo(s.p, payload);
#endif
    result = "{\"ok\":true,\"started\":true,\"lang\":\"" + lang +
             "\",\"reqId\":" + std::to_string(reqId) + "}";
    return true;
}

static bool handleExecStop(CefRefPtr<CefProcessMessage> msg, std::string& result) {
    auto args = msg->GetArgumentList();
    std::string lang = args->GetString(2).ToString();
    PersistSess& s = g_persist[LangIndex(lang)];
    s.stop = true;
    stopPersistSess(s);
    result = "{\"ok\":true,\"lang\":\"" + lang + "\",\"msg\":\"长驻 " + lang + " 已停止\"}";
    return true;
}

bool dispatchInterpreterCmd(const std::string& cmd,
                            CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame,
                            const std::string& sessionId,
                            std::string& result) {
    if (cmd == "exec")       return handleExec(msg, frame, result);
    if (cmd == "exec_start") return handleExecStart(msg, frame, result);
    if (cmd == "exec_send")  return handleExecSend(msg, result);
    if (cmd == "exec_stop")  return handleExecStop(msg, result);
    return false;
}

static std::string buildGetStatusJson() {
#ifdef _WIN32
    auto rows = proc::GetRows();
    std::string json = "[";
    for (size_t i = 0; i < rows.size(); i++) {
        int len = WideCharToMultiByte(CP_UTF8, 0, rows[i].c_str(), -1, NULL, 0, NULL, NULL);
        std::string u8(len > 0 ? len - 1 : 0, 0);
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, rows[i].c_str(), -1, &u8[0], len, NULL, NULL);
        if (i) json += ",";
        json += "\"" + u8 + "\"";
    }
    json += "]";
    return json;
#else
    auto rows = proc::GetRows();
    std::string json = "[";
    for (size_t i = 0; i < rows.size(); i++) {
        if (i) json += ",";
        json += "\"" + rows[i] + "\"";
    }
    json += "]";
    return json;
#endif
}

bool dispatchProcControlCmd(const std::string& cmd,
                            CefRefPtr<CefProcessMessage> msg,
                            CefRefPtr<CefFrame> frame,
                            const std::string& sessionId,
                            std::string& result) {
    if (cmd == "get_status") {
        result = buildGetStatusJson();
        return true;
    }
    if (cmd == "kill_all") {
        proc::TerminateAll();
        result = "{\"ok\":true,\"msg\":\"已终止\"}";
        return true;
    }
    if (cmd == "get_proc_tree") {
        int reqId = atoi(msg->GetArgumentList()->GetString(4).ToString().c_str());
        std::string json = BuildProcTreeJson();
        Log("get_proc_tree: sync done len=%zu", json.size());
        result = "{\"ok\":true,\"reqId\":" + std::to_string(reqId) + ",\"output\":" + json + "}";
        return true;
    }
    return false;
}

std::string FrameIdentifierAsString(CefRefPtr<CefFrame> frame) {
    std::string sid = frame->GetIdentifier().ToString();
    if (sid.empty()) sid = "frame0";
    return sid;
}

}
