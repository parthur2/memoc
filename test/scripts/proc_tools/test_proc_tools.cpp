// test_proc_tools.cpp —— 内置子程序工具(proc_run/proc_kill/proc_status/proc_list)与 processlist_block 数据链的回归测试。
// 覆盖:同步执行 / 后台长跑 / 运行中列表 / 跨会话隔离 / 列表渲染 / 状态查询 / 终止 / shell 复用。
// 断言:每项独立 PASS/FAIL;任一 FAIL → 退出码 1。
#include <cstdio>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

#include "infra/infra.h"
#include "infra/entity/context.h"
#include "infra/entity/proc_info.h"
#include "infra/entity/tool_call.h"
#include "infra/prompt/prompt.h"
#include "infra/tool/builtin/proc/proc_slot.h"
#include "infra/tool/builtin/proc/proc.h"
#include "support/path_util.h"
#include "support/text_util.h"

using agent::infra::AgentContext;
using agent::infra::ProcInfo;
using agent::infra::PromptInput;
using agent::infra::ToolCall;
using agent::infra::ToolResult;

namespace {

int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.empty() ? "" : " | ", detail.c_str());
    std::fflush(stdout);
    if (!ok) g_fail++;
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

AgentContext makeCtx(const std::string& sid) {
    AgentContext ctx;
    ctx.session_id = sid;
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    return ctx;
}

// 长跑程序的启动参数(Windows=ping -t；POSIX=sleep 300)。
std::string longRunArgs() {
#ifdef _WIN32
    return R"({"exe":"ping","args":"-t 127.0.0.1","wait":false})";
#else
    return R"({"exe":"/bin/sleep","args":"300","wait":false})";
#endif
}

// 会结束的命令(输出 MEMOC_PROC_OK)。
std::string quickRunArgs() {
#ifdef _WIN32
    return R"({"exe":"cmd.exe","args":"/d /c \"echo MEMOC_PROC_OK\"","wait":true,"timeout_ms":15000})";
#else
    return R"({"exe":"/bin/sh","args":"-c \"echo MEMOC_PROC_OK\"","wait":true,"timeout_ms":15000})";
#endif
}

// 从 proc_run 的 JSON 输出里取 pid 字段。
long long pidOf(const std::string& json) {
    const std::string k = "\"pid\":";
    size_t p = json.find(k);
    if (p == std::string::npos) return 0;
    p += k.size();
    long long v = 0;
    while (p < json.size() && json[p] >= '0' && json[p] <= '9') {
        v = v * 10 + (json[p] - '0');
        ++p;
    }
    return v;
}

#ifdef _WIN32
// pid 指定的进程是否还活着。
bool isAlive(unsigned long pid) {
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return false;
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    return code == STILL_ACTIVE;
}

// 统计同名活进程数量（用基线差值判断"我新起的那个有没有被清掉"，
// 避免被其它测试残留的同名进程干扰）。
int countLive(const std::string& exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    const std::wstring want = memoc::util::utf8ToWide(exeName);
    int n = 0;
    PROCESSENTRY32W e; e.dwSize = sizeof(e);
    if (Process32FirstW(snap, &e)) {
        do {
            if (wcsicmp(e.szExeFile, want.c_str()) != 0) continue;
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
            if (!h) continue;
            DWORD code = 0;
            GetExitCodeProcess(h, &code);
            CloseHandle(h);
            if (code == STILL_ACTIVE) ++n;
        } while (Process32NextW(snap, &e));
    }
    CloseHandle(snap);
    return n;
}
#else
// POSIX:/proc/<pid> 存在即活着。
bool isAlive(unsigned long pid) {
    if (!pid) return false;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%lu", pid);
    return access(path, F_OK) == 0;
}

// POSIX:遍历 /proc/*/comm 统计同名进程数。
int countLive(const std::string& exeName) {
    DIR* d = opendir("/proc");
    if (!d) return 0;
    struct dirent* de;
    int n = 0;
    while ((de = readdir(d)) != nullptr) {
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        char path[128];
        snprintf(path, sizeof(path), "/proc/%s/comm", de->d_name);
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        char name[256] = {0};
        size_t r = fread(name, 1, sizeof(name) - 1, f);
        fclose(f);
        if (!r) continue;
        while (r > 0 && (name[r - 1] == '\n' || name[r - 1] == '\r')) name[--r] = '\0';
        if (exeName == name) ++n;
    }
    closedir(d);
    return n;
}
#endif

// --- 0. 回归:resolveUnderRoot 对"叶子尚不存在"的路径必须放行 ---
//     踩过的坑:weakly_canonical 的返回值被丢弃 → root 与 target 只有一边被规范化
//     → 合法路径被误判成越权(MSVC 报 C4834 弃用返回值,那条警告是致命的)。
static void testResolveUnderRoot() {
    {
        const std::filesystem::path tmpdir = std::filesystem::temp_directory_path();
        const std::string root = tmpdir.string();
        std::string o1, e1;
        const std::string missing = (tmpdir / "memoc_missing_probe.log").string();
        check(memoc::util::resolveUnderRoot(missing, root, &o1, &e1),
              "project_dir 下尚不存在的文件应放行", e1);
        check(!o1.empty(), "放行时给出归一化后的绝对路径", o1);
    }

    const std::string sid = "proc_tools_test_sid";
    AgentContext ctx = makeCtx(sid);
}

// --- 1. proc_run 同步执行一个会结束的命令 ---
static void testProcRunSync(AgentContext& ctx) {
    ToolCall tc;
    tc.name = "proc_run";
    tc.arguments_json = quickRunArgs();
    ToolResult r = agent::infra::builtin::proc::run(ctx, tc);
    check(r.ok, "proc_run 同步执行成功", r.error);
    check(contains(r.output, "MEMOC_PROC_OK"), "proc_run 输出含预期文本", r.output);
    check(contains(r.output, "\"exit_code\":0"), "proc_run exit_code=0", r.output);
    check(contains(r.output, "\"exited\":true"), "proc_run 标记已退出", r.output);
}

// --- 2. proc_run 后台长跑(wait=false) ---
static long long testProcRunBackground(AgentContext& ctx) {
    ToolCall tc;
    ToolResult r;
    tc.name = "proc_run";
    tc.arguments_json = longRunArgs();
    r = agent::infra::builtin::proc::run(ctx, tc);
    check(r.ok, "proc_run 后台启动成功", r.error);
    const long long pid = pidOf(r.output);
    check(pid > 0, "proc_run 返回 pid", r.output);
    check(contains(r.output, "\"timed_out\":false"), "后台启动不超时", r.output);
    return pid;
}

// --- 3. 运行中列表能查到该 pid，且字段齐全 ---
static std::vector<ProcInfo> testRunningList(const std::string& sid, long long pid) {
    std::vector<ProcInfo> list = agent::infra::builtin::proc::collectRunning(sid);
    bool found = false;
    for (const auto& p : list) {
        if (p.pid == pid) { found = true; break; }
    }
    check(found, "collectRunning 能查到后台进程", "pid=" + std::to_string(pid));
    for (const auto& p : list) {
        if (p.pid != pid) continue;
        check(!p.proc_id.empty(), "进程信息含程序 id", p.proc_id);
        check(!p.start_time.empty(), "进程信息含启动时间", p.start_time);
        check(!p.exe_path.empty(), "进程信息含程序位置", p.exe_path);
        check(!p.label.empty(), "进程信息含信息(命令描述)", p.label);
        check(p.running, "进程信息标记运行中");
    }
    return list;
}

// --- 4. 跨会话隔离:别的会话看不到 ---
static void testSessionIsolation(long long pid) {
    std::vector<ProcInfo> other = agent::infra::builtin::proc::collectRunning("another_sid");
    bool leaked = false;
    for (const auto& p : other) {
        if (p.pid == pid) leaked = true;
    }
    check(!leaked, "跨会话隔离(别的会话看不到该进程)");
}

// --- 5. processlist_block 渲染:pid/程序id/启动时间/程序位置 ---
static void testProcessListBlock(const std::vector<ProcInfo>& list, long long pid) {
    {
        agent::PromptBuilder pb;
        pb.addAgentPrompt("HEAD\n{processlist_block}\nTAIL");
        PromptInput in;
        in.processes = list;
        const std::string sys = pb.buildSystem(in);
        check(contains(sys, "HEAD") && contains(sys, "TAIL"), "processlist_block 占位符被替换");
        check(contains(sys, "pid=" + std::to_string(pid)), "渲染含 pid", sys);
        check(contains(sys, "程序id="), "渲染含程序 id", sys);
        check(contains(sys, "启动时间="), "渲染含启动时间", sys);
        check(contains(sys, "位置="), "渲染含程序位置", sys);
        check(contains(sys, "信息="), "渲染含信息", sys);

        // 无运行中程序 → 整段隐藏
        PromptInput empty_in;
        const std::string sys2 = pb.buildSystem(empty_in);
        check(!contains(sys2, "pid="), "无运行中程序时 processlist_block 为空", sys2);
    }
}

// --- 6. proc_status 查状态 ---
static void testProcStatus(AgentContext& ctx, long long pid) {
    ToolCall tc;
    ToolResult r;
    tc.name = "proc_status";
    tc.arguments_json = "{\"pid\":" + std::to_string(pid) + "}";
    r = agent::infra::builtin::proc::run(ctx, tc);
    check(r.ok, "proc_status 查询成功", r.error);
    check(contains(r.output, "\"known\":true"), "proc_status 认得该 pid", r.output);
    check(contains(r.output, "\"running\":true"), "proc_status 显示仍在运行", r.output);
}

// --- 7. 跨会话 kill 被拒 ---
static void testCrossSessionKill(long long pid) {
    {
        AgentContext other_ctx = makeCtx("another_sid");
        ToolCall kc;
        kc.name = "proc_kill";
        kc.arguments_json = "{\"pid\":" + std::to_string(pid) + "}";
        ToolResult kr = agent::infra::builtin::proc::run(other_ctx, kc);
        check(!kr.ok, "跨会话 kill 被拒绝", kr.output);
        check(contains(kr.error, "不属于当前会话"), "跨会话 kill 错误信息明确", kr.error);
    }
}

// --- 8. proc_list 能列出 ---
static void testProcList(AgentContext& ctx) {
    ToolCall tc;
    ToolResult r;
    tc.name = "proc_list";
    tc.arguments_json = "{}";
    r = agent::infra::builtin::proc::run(ctx, tc);
    check(r.ok, "proc_list 查询成功", r.error);
    check(contains(r.output, "\"count\":1"), "proc_list 数量正确", r.output);
}

// --- 9. proc_kill 终止 ---
static void testProcKill(AgentContext& ctx, long long pid) {
    ToolCall tc;
    ToolResult r;
    tc.name = "proc_kill";
    tc.arguments_json = "{\"pid\":" + std::to_string(pid) + "}";
    r = agent::infra::builtin::proc::run(ctx, tc);
    check(r.ok, "proc_kill 成功", r.error);
    check(contains(r.output, "\"killed\":true"), "proc_kill 确认已终止", r.output);
}

// --- 10. 终止后不再出现在运行中列表 ---
static void testGoneAfterKill(AgentContext& ctx, long long pid, const std::string& sid) {
    {
        bool still = false;
        for (const auto& p : agent::infra::builtin::proc::collectRunning(sid)) {
            if (p.pid == pid) still = true;
        }
        check(!still, "终止后从运行中列表消失");
    }
}

// --- 11. shell 复用 proc 通道(回归:改造后 shell 仍正常) ---
static void testShellReuse(AgentContext& ctx) {
    {
        ToolCall sc;
        sc.name = "shell";
        sc.arguments_json = R"({"cmd":"echo SHELL_VIA_PROC_OK"})";
        ToolResult sr = agent::infra::builtin::proc::runShell(ctx, "echo SHELL_VIA_PROC_OK");
        check(sr.ok, "shell 走 proc 通道成功", sr.error);
        check(contains(sr.output, "SHELL_VIA_PROC_OK"), "shell 输出含预期文本", sr.output);
    }
}

// --- 12. shell 失败退出码如实回报 ---
static void testShellExitCode(AgentContext& ctx) {
    {
        ToolResult sr = agent::infra::builtin::proc::runShell(ctx, "exit 3");
        check(!sr.ok, "shell 非 0 退出码视为失败", sr.output);
        check(contains(sr.error, "exit=3"), "shell 回报实际退出码", sr.error);
    }
}

// --- 12b. 退出码语义:白名单命令 exit=1 = "没匹配到"(不是失败) ---
//     依据 1/18 会话:findstr 没匹配到时退出码 1,产品却报成 error,
//     模型被无意义的失败信息带偏。语义来自 agent yaml(shell_no_result_commands)。
static void testShellNoResult(AgentContext& ctx) {
        //     ⚠ 搜索目标必须用**绝对路径**:相对路径依赖 cwd,
        //       cwd 不对时文件不存在 ⇒ findstr 报"无法打开" ⇒ 那是真错误(12d 口径),不是"没匹配到"。
        {
            agent::infra::AgentContext c2 = ctx;
            c2.shell_no_result_commands = {"findstr", "grep"};
            const std::filesystem::path tmpdir = std::filesystem::temp_directory_path();
            const std::string probeAbs = (tmpdir / "memoc_nomatch_probe.txt").string();
            // 造一个内容已知、**不含**目标 token 的文件
            {
                std::ofstream pf(probeAbs, std::ios::binary);
                pf << "MEMOC_PROBE_LINE\n";
            }
    #ifdef _WIN32
            // 搜索一个必然不存在的关键词 ⇒ 退出码 1(没匹配到,无输出)
            const std::string noMatchCmd =
                "findstr /C:__MEMOC_NO_SUCH_TOKEN____ \"" + probeAbs + "\"";
    #else
            const std::string noMatchCmd = "grep -q __MEMOC_NO_SUCH_TOKEN____ \"" + probeAbs + "\"";
    #endif
            ToolResult sr = agent::infra::builtin::proc::runShell(c2, noMatchCmd);
            check(sr.ok, "白名单命令 exit=1 视为「没匹配到」而非失败", sr.error);
            check(contains(sr.output, "没有匹配到"), "输出明确说明是没匹配到", sr.output);
            std::error_code ec;
            std::filesystem::remove(probeAbs, ec);

            // 不在白名单里的命令 exit=1 仍然是失败
            agent::infra::AgentContext c3 = ctx;
            c3.shell_no_result_commands = {"findstr"};
            ToolResult sr2 = agent::infra::builtin::proc::runShell(c3, "exit 1");
            check(!sr2.ok, "非白名单命令 exit=1 仍视为失败", sr2.output);
        }
}

// --- 12c. 命令不存在必须明确告诉模型换等价命令 ---
static void testShellCommandMissing(AgentContext& ctx) {
    {
        ToolResult sr = agent::infra::builtin::proc::runShell(ctx, "memoc_no_such_cmd_xyz");
        check(!sr.ok, "命令不存在视为失败", sr.output);
        check(contains(sr.error, "命令不存在"), "错误信息明确指出命令不存在", sr.error);
    }
}

// --- 12d. 目标文件不存在(不是"没匹配到")仍按真错误报 ---
static void testShellTargetMissing(AgentContext& ctx) {
    {
        agent::infra::AgentContext c4 = ctx;
        c4.shell_no_result_commands = {"findstr", "grep"};
        ToolResult sr = agent::infra::builtin::proc::runShell(
            c4, "findstr /C:__MEMOC_NO_SUCH_TOKEN____ __memoc_no_such_file__.txt");
        check(!sr.ok, "目标文件不存在仍是真错误(不是没匹配到)", sr.output);
    }
}

// --- 13. 子进程输出必须转成合法 UTF-8(cmd.exe 用 GBK 代码页) ---
//     非法 UTF-8 进 SQLite 的 TEXT 列 → 该行整行解码失败，谁也读不出来。
static void testUtf8Output(AgentContext& ctx) {
        {
    #ifdef _WIN32
            const std::string args =
                R"({"exe":"cmd.exe","args":"/d /c \"echo 中文测试\"","wait":true,"timeout_ms":15000})";
    #else
            const std::string args =
                R"({"exe":"/bin/sh","args":"-c \"echo 中文测试\"","wait":true,"timeout_ms":15000})";
    #endif
            ToolCall cc;
            cc.name = "proc_run";
            cc.arguments_json = args;
            ToolResult cr = agent::infra::builtin::proc::run(ctx, cc);
            check(cr.ok, "中文输出执行成功", cr.error);
            check(memoc::util::isValidUtf8(cr.output), "输出是合法 UTF-8", cr.output);
            check(contains(cr.output, "中文测试"), "中文内容如实回传", cr.output);
        }
}

// --- 14. shell 超时:终止该命令及其子进程(不留活口) ---
static void testShellTimeout(AgentContext& ctx, const std::string& sid) {
        {
    #ifdef _WIN32
            const std::string longCmd = "ping -t 127.0.0.1";
            const std::string childExe = "ping.exe";
    #else
            const std::string longCmd = "sleep 300";
            const std::string childExe = "sleep";
    #endif
            // 基线:本测试之前系统里已有多少个同名进程(其它用例可能留了残余)
            const int before = countLive(childExe);
            ToolResult sr = agent::infra::builtin::proc::runShell(ctx, longCmd, 200);
            check(!sr.ok, "shell 超时视为失败", sr.output);
            check(contains(sr.error, "超时"), "shell 超时错误信息明确", sr.error);
            check(contains(sr.error, "已终止"), "shell 超时明确告知已终止", sr.error);

            // 超时后进程应已消失(不在运行中列表里)
            std::vector<ProcInfo> after = agent::infra::builtin::proc::collectRunning(sid);
            bool still_there = false;
            for (const auto& p : after) {
                if (p.label.find("ping") != std::string::npos ||
                    p.label.find("sleep") != std::string::npos) {
                    still_there = true;
                }
            }
            check(!still_there, "shell 超时后进程已从运行中列表消失");

            // 子进程也必须一起没了(不能只杀本体)——用基线差值判断
            const int after_count = countLive(childExe);
            check(after_count <= before, "shell 超时后子进程也已被终止",
                  "before=" + std::to_string(before) + " after=" + std::to_string(after_count));
        }
}

// --- 15. proc_run 传 timeout_ms 限时;超时应终止进程树 ---
static void testProcRunTimeout(AgentContext& ctx) {
        {
    #ifdef _WIN32
            const std::string args =
                R"({"exe":"ping","args":"-t 127.0.0.1","wait":true,"timeout_ms":200})";
            const std::string exeName = "ping.exe";
    #else
            const std::string args =
                R"({"exe":"/bin/sleep","args":"300","wait":true,"timeout_ms":200})";
            const std::string exeName = "sleep";
    #endif
            const int before = countLive(exeName);
            ToolCall tc2;
            tc2.name = "proc_run";
            tc2.arguments_json = args;
            ToolResult r2 = agent::infra::builtin::proc::run(ctx, tc2);
            check(r2.ok, "proc_run 限时等待返回 ok", r2.error);
            check(contains(r2.output, "\"timed_out\":true"), "proc_run 报告超时", r2.output);
            check(contains(r2.output, "\"killed\":true"), "proc_run 报告已终止", r2.output);
            const long long pid2 = pidOf(r2.output);
            check(pid2 > 0, "proc_run 超时也回报 pid", r2.output);
            check(!isAlive((unsigned long)pid2), "proc_run 超时后该进程已死");
            check(countLive(exeName) <= before, "proc_run 超时后该进程也已死");
        }
}

// --- 16. log_file 双写:输出同时落盘 + 内存里照样能查(实时) ---
static void testLogFileDualWrite(AgentContext& ctx, const std::string& sid) {
        {
    #ifdef _WIN32
            const std::string runExe = "cmd.exe";
            const std::string runArgs = "/d /c \\\"echo MEMOC_LOG_OK\\\"";
    #else
            const std::string runExe = "/bin/sh";
            const std::string runArgs = "-c \\\"echo MEMOC_LOG_OK\\\"";
    #endif
            const std::filesystem::path tmpdir = std::filesystem::temp_directory_path();
            AgentContext lctx = makeCtx(sid);
            lctx.project_dir = tmpdir.string();
            const std::string logAbs = (tmpdir / "memoc_proc_test.log").string();

            ToolCall lc;
            lc.name = "proc_run";
            lc.arguments_json = R"({"exe":")" + runExe + R"(","args":")" + runArgs +
                                R"(","wait":true,"timeout_ms":15000,"log_file":"memoc_proc_test.log"})";
            ToolResult lr = agent::infra::builtin::proc::run(lctx, lc);
            check(lr.ok, "proc_run 带 log_file 成功", lr.error);
            check(contains(lr.output, "log_file"), "proc_run 回报 log_file 路径", lr.output);

            // 文件确实落盘且含程序输出
            std::ifstream lf(logAbs, std::ios::binary);
            std::stringstream lss;
            lss << lf.rdbuf();
            const std::string logText = lss.str();
            check(contains(logText, "MEMOC_LOG_OK"), "log_file 落盘含程序输出", logText);
            check(contains(lr.output, "MEMOC_LOG_OK"), "log_file 双写时内存输出也还在", lr.output);

            // 内存侧(proc_status)照样能拿到实时输出 → 证明是"双写"不是"改道"
            const long long lpid = pidOf(lr.output);
            ToolCall sc2;
            sc2.name = "proc_status";
            sc2.arguments_json = "{\"pid\":" + std::to_string(lpid) + "}";
            ToolResult sr2 = agent::infra::builtin::proc::run(lctx, sc2);
            check(contains(sr2.output, "MEMOC_LOG_OK"), "proc_status 仍能取到内存里的实时输出", sr2.output);

            std::error_code rmec;
            std::filesystem::remove(logAbs, rmec);
        }
}

// --- 17. log_file 越权被拒(路径逃出 project_dir) ---
static void testLogFileEscape(AgentContext& ctx, const std::string& sid) {
        {
    #ifdef _WIN32
            const std::string escape = "C:/memoc_escape_probe.log";
            const std::string runExe = "cmd.exe";
            const std::string runArgs = "/d /c \\\"echo ESC\\\"";
    #else
            const std::string escape = "/tmp/memoc_escape_probe.log";
            const std::string runExe = "/bin/sh";
            const std::string runArgs = "-c \\\"echo ESC\\\"";
    #endif
            const std::filesystem::path tmpdir = std::filesystem::temp_directory_path();
            AgentContext lctx = makeCtx(sid);
            lctx.project_dir = tmpdir.string();
            ToolCall ec;
            ec.name = "proc_run";
            ec.arguments_json = R"({"exe":")" + runExe + R"(","args":")" + runArgs +
                                R"(","wait":true,"timeout_ms":15000,"log_file":")" + escape + "\"}";
            ToolResult er = agent::infra::builtin::proc::run(lctx, ec);
            check(!er.ok, "log_file 越权被拒绝", er.output);
            check(contains(er.error, "log_file"), "越权错误信息明确", er.error);
        }
}

// --- 18. 输出上限:超限丢弃最旧的、只保留最新的一段 ---
static void testOutputLimit() {
    {
        agent::infra::builtin::proc_slot::Slot s;
        s.out_limit = 100;
        std::string full;
        for (int i = 0; i < 50; ++i) {
            const std::string chunk = "ABCDEFGHIJ";
            agent::infra::builtin::proc_slot::append(&s, chunk);
            full += chunk;
        }
        check(s.out_truncated, "超限后标记已截断");
        check(s.out.size() <= 100, "保留长度不超过上限",
              "size=" + std::to_string(s.out.size()));
        check(s.out.size() > 0, "截断后仍保留内容");
        // 保留的必须是**最新的一段**（全量流的后缀），不能是前缀
        check(full.compare(full.size() - s.out.size(), s.out.size(), s.out) == 0,
              "保留的是最新的一段(全量流的后缀)", s.out.substr(0, 40));
    }
}

// --- 19. 截断点必须对齐 UTF-8 字符边界(切半个中文字会产生非法 UTF-8) ---
static void testUtf8Boundary() {
    {
        agent::infra::builtin::proc_slot::Slot s;
        // 刻意让裁剪点落在多字节字符中间
        s.out_limit = 103;
        for (int i = 0; i < 60; ++i) agent::infra::builtin::proc_slot::append(&s, "中");
        check(s.out_truncated, "多字节内容也触发截断");
        check(memoc::util::isValidUtf8(s.out), "截断后仍是合法 UTF-8",
              "size=" + std::to_string(s.out.size()));
    }
}

// --- 20. log_file 边跑边可读(写入必须立刻 flush,否则磁盘上是空的) ---
static void testLogFileLive(AgentContext& ctx, const std::string& sid) {
        {
            const std::filesystem::path tmpdir = std::filesystem::temp_directory_path();
            AgentContext lctx = makeCtx(sid);
            lctx.project_dir = tmpdir.string();
            const std::string logAbs = (tmpdir / "memoc_proc_live.log").string();
    #ifdef _WIN32
            const std::string args = R"({"exe":"ping","args":"-t 127.0.0.1","wait":false,)"
                                     R"("log_file":"memoc_proc_live.log"})";
    #else
            const std::string args = R"({"exe":"/bin/sh","args":"-c \"while true; do echo TICK; sleep 1; done\"",)"
                                     R"("wait":false,"log_file":"memoc_proc_live.log"})";
    #endif
            ToolCall lc;
            lc.name = "proc_run";
            lc.arguments_json = args;
            ToolResult lr = agent::infra::builtin::proc::run(lctx, lc);
            check(lr.ok, "后台带 log_file 启动成功", lr.error);
            const long long lpid = pidOf(lr.output);

            // 进程还在跑,文件里就应该已经有内容(不能靠进程退出时的 close 才落盘)
            size_t size = 0;
            for (int i = 0; i < 20 && size == 0; ++i) {
                std::error_code ec;
                size = (size_t)std::filesystem::file_size(logAbs, ec);
                if (size == 0) std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }
            check(size > 0, "进程还在跑时日志文件已有内容(写入立刻 flush)", "size=" + std::to_string(size));

            if (lpid > 0) {
                ToolCall kc;
                kc.name = "proc_kill";
                kc.arguments_json = "{\"pid\":" + std::to_string(lpid) + "}";
                agent::infra::builtin::proc::run(lctx, kc);
            }
            std::error_code rmec;
            std::filesystem::remove(logAbs, rmec);
        }
}

// --- 21. proc_kill 目标已退出:报 already_exited(而不是误导性的"终止失败") ---
static void testKillAlreadyExited(AgentContext& ctx) {
        {
    #ifdef _WIN32
            const std::string args = R"({"exe":"cmd.exe","args":"/d /c \"echo GONE\"",)"
                                     R"("wait":true,"timeout_ms":15000})";
    #else
            const std::string args = R"({"exe":"/bin/sh","args":"-c \"echo GONE\"",)"
                                     R"("wait":true,"timeout_ms":15000})";
    #endif
            ToolCall rc;
            rc.name = "proc_run";
            rc.arguments_json = args;
            ToolResult rr = agent::infra::builtin::proc::run(ctx, rc);
            const long long rpid = pidOf(rr.output);
            check(rpid > 0, "已退出的进程仍能按 pid 查到", rr.output);

            ToolCall kc;
            kc.name = "proc_kill";
            kc.arguments_json = "{\"pid\":" + std::to_string(rpid) + "}";
            ToolResult kr = agent::infra::builtin::proc::run(ctx, kc);
            check(kr.ok, "对已退出进程 kill 不报失败", kr.error);
            check(contains(kr.output, "\"already_exited\":true"), "明确回报 already_exited", kr.output);
        }
}

// --- 清理:收掉本测试启动的后台进程(不留残余给后续测试/机器) ---
static void cleanupBackground(AgentContext& ctx, long long pid) {
    if (pid > 0) {
        ToolCall kc;
        kc.name = "proc_kill";
        kc.arguments_json = "{\"pid\":" + std::to_string(pid) + "}";
        agent::infra::builtin::proc::run(ctx, kc);
    }
}

}  // namespace

int main() {
    std::string err;
    if (!agent::infra::Infra::instance().init(&err)) {
        std::printf("FAIL Infra::init: %s\n", err.c_str());
        return 1;
    }

    const std::string sid = "proc_tools_test_sid";
    AgentContext ctx = makeCtx(sid);

    testResolveUnderRoot();
    testProcRunSync(ctx);
    const long long pid = testProcRunBackground(ctx);
    const std::vector<ProcInfo> list = testRunningList(sid, pid);
    testSessionIsolation(pid);
    testProcessListBlock(list, pid);
    testProcStatus(ctx, pid);
    testCrossSessionKill(pid);
    testProcList(ctx);
    testProcKill(ctx, pid);
    testGoneAfterKill(ctx, pid, sid);
    testShellReuse(ctx);
    testShellExitCode(ctx);
    testShellNoResult(ctx);
    testShellCommandMissing(ctx);
    testShellTargetMissing(ctx);
    testUtf8Output(ctx);
    testShellTimeout(ctx, sid);
    testProcRunTimeout(ctx);
    testLogFileDualWrite(ctx, sid);
    testLogFileEscape(ctx, sid);
    testOutputLimit();
    testUtf8Boundary();
    testLogFileLive(ctx, sid);
    testKillAlreadyExited(ctx);
    cleanupBackground(ctx, pid);

    std::printf("\n%s: %d 项失败\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE", g_fail);
    std::fflush(stdout);
    return g_fail == 0 ? 0 : 1;
}