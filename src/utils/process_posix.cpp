// utils/process_posix.cpp —— 通用子进程管理模块的 **Linux / macOS** 实现
// 子进程树：所有 joinGroup 子进程加入统一进程组（setpgid），KillTree 用 kill(-pgid, SIGKILL)。
// 本 TU 只在 Linux/macOS 编译（构建时按平台选文件，不靠 #ifdef 包裹 —— 编错平台会直接报错）。
#include "process.h"
#include "platform/platform.h"
#include "support/thread_guard.h"
#include "support/warn_log.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <mutex>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace proc {

static std::mutex g_mtx;
static std::vector<Proc> g_procs;
static bool g_terminated = false;
static std::atomic<bool> g_monitorStop{false};
static std::thread g_monitor;
static ExitCallback g_exitCb = NULL;
static EnvProvider g_envProvider;

void SetEnvProvider(EnvProvider p) { g_envProvider = std::move(p); }

namespace {

/// 注入给子进程的 memoc 段（shim → 激活版本 → ~/.local/bin → ~/.skillhub）。
std::string injectedPathValue() {
    if (!g_envProvider) return std::string();
    std::map<std::string, std::string> env;
    g_envProvider(&env);
    auto it = env.find(kEnvPathPrepend);
    if (it == env.end()) it = env.find("PATH");
    if (it == env.end()) return std::string();
    return it->second;
}

/// 在 PATH 串里找可执行文件（按 ':' 分目录，逐个查 X_OK）。
std::string findInPath(const std::string& path, const std::string& exe) {
    size_t start = 0;
    while (start <= path.size()) {
        const size_t pos = path.find(':', start);
        const std::string dir =
            path.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
        if (!dir.empty() && ::access((dir + "/" + exe).c_str(), X_OK) == 0) return dir + "/" + exe;
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    return std::string();
}

}  // namespace

std::string ResolveExePath(const std::string& exe) {
    if (exe.empty() || exe.find('/') != std::string::npos) return exe;
    const std::string injected = injectedPathValue();
    if (!injected.empty()) {
        const std::string hit = findInPath(injected, exe);
        if (!hit.empty()) return hit;
    }
    const char* sys = ::getenv("PATH");
    if (sys) {
        const std::string hit = findInPath(sys, exe);
        if (!hit.empty()) return hit;
    }
    return exe;
}

// ============ process 独立日志（UTF-8，写 process.log）============
static std::string g_logPath;
void SetLogFile(const char* path) { g_logPath = (path && path[0]) ? path : ""; }

static void WriteLog(const char* level, const char* fmt, va_list a) {
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, a);
    std::string p = g_logPath.empty() ? (plat::ExeDir() + "process.log") : g_logPath;
    FILE* f = fopen(p.c_str(), "ab"); if (!f) return;
    time_t t = time(NULL); struct tm lt; localtime_r(&t, &lt);
    char head[64]; snprintf(head, sizeof(head), "[%02d:%02d:%02d] [%s] ", lt.tm_hour, lt.tm_min, lt.tm_sec, level);
    fwrite(head, 1, strlen(head), f); fwrite(buf, 1, strlen(buf), f);
    fwrite("\n", 1, 1, f); fclose(f);
}
void LogInfo(const char* fmt, ...)  { va_list a; va_start(a, fmt);  WriteLog("INFO",  fmt, a); va_end(a); }
void LogWarn(const char* fmt, ...)  { va_list a; va_start(a, fmt);  WriteLog("WARN",  fmt, a); va_end(a); }
void LogError(const char* fmt, ...) { va_list a; va_start(a, fmt);  WriteLog("ERROR", fmt, a); va_end(a); }

// 引号感知参数解析（args 形如 "\"/path/exec.js\" --name=1"）
static std::vector<std::string> ParseArgs(const std::string& s) {
    std::vector<std::string> out; std::string cur; bool inq = false;
    for (char c : s) {
        if (c == '"' && !inq) { inq = true; }
        else if (c == '"' && inq) { inq = false; }
        else if ((c == ' ' || c == '\t') && !inq) { if (!cur.empty()) { out.push_back(cur); cur.clear(); } }
        else cur += c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// 后台监视线程：轮询登记子进程，检测退出 → 更新状态 + 日志 + 回调
static void monitorLoopBody() {
    while (!g_monitorStop) {
        std::vector<Proc> exits;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            for (auto& p : g_procs) {
                if (p.state != PS_Running || p.pid <= 0) continue;
                if (kill(p.pid, 0) != 0) {
                    int st = 0; waitpid(p.pid, &st, WNOHANG);
                    long code = WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 1 : 1);
                    p.state = (code == 0) ? PS_Exited : PS_ExitedAbnormal;
                    p.exitCode = code;
                    exits.push_back(p);
                }
            }
        }
        for (auto& p : exits) {
            if (p.state == PS_ExitedAbnormal)
                LogError("[proc] pid=%ld %s 已退出 code=%ld (异常退出)", p.pid, p.exe.c_str(), p.exitCode);
            else
                LogInfo("[proc] pid=%ld %s 已退出 code=%ld (正常退出)", p.pid, p.exe.c_str(), p.exitCode);
            if (g_exitCb) g_exitCb(p, p.exitCode, p.state == PS_ExitedAbnormal);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

static void MonitorLoop() {
    // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
    memoc::util::thread_guard::Context gctx;
    gctx.module = "proc_monitor";
    memoc::util::thread_guard::run(gctx, []() { monitorLoopBody(); },
        [](const std::string& module, const std::string& what) {
            memoc::util::logWarn("子进程监视线程异常已兜住（进程未崩）: module=" +
                                 module + " : " + what);
        });
}

bool Init() {
    plat::Init();
    if (g_monitor.joinable()) {
        LogInfo("[proc] Init 幂等：进程组已初始化，直接返回");
        return true;
    }
    g_terminated = false; g_procs.clear();
    g_monitorStop = false;
    g_monitor = std::thread(MonitorLoop);
    LogInfo("[proc] 进程组模式已初始化；监视线程已启动");
    return true;
}

// 把 provider 写的 PATH_PREPEND 与父进程完整 PATH 合并成最终 PATH。
// 不变式：子进程 PATH ⊇ 父进程 PATH —— runtime 注入只做加法，不替换父环境。
static void mergePathPrepend(std::map<std::string, std::string>* env) {
    const auto it = env->find(kEnvPathPrepend);
    if (it == env->end()) return;
    const std::string prepend = it->second;
    env->erase(it);
    if (env->find("PATH") != env->end()) return;
    const char* parent = std::getenv("PATH");
    std::string merged = prepend;
    if (!merged.empty() && parent && *parent) merged += ":";
    if (parent) merged += parent;
    (*env)["PATH"] = merged;
}

// StartU8 用 UTF-8 字符串启动子进程（跨平台统一入口），POSIX 与 Start 同签名。
Proc StartU8(const std::string& exe, const std::string& args, const StartOptions& opt) {
    return Start(exe, args, opt);
}

// 运行任意子程序：opt 决定是否入进程组、是否建管道、tag、cwd。
Proc Start(const std::string& exe, const std::string& args, const StartOptions& opt) {
    Proc p;
    std::vector<std::string> av;
    if (!args.empty()) av = ParseArgs(args);
    plat::Proc pp;
    std::map<std::string, std::string> env;
    if (g_envProvider) g_envProvider(&env);
    mergePathPrepend(&env);
    const std::vector<std::pair<std::string, std::string>> envList(env.begin(), env.end());
    if (!plat::Spawn(exe, av, opt.join_job, opt.with_pipes, pp, opt.cwd, envList) || pp.pid <= 0) {
        LogError("[proc] 启动失败 (%s)", exe.c_str());
        return p;
    }
    p.pid = pp.pid; p.inGroup = pp.inGroup; p.exe = exe;
    p.hStdinW = pp.in.a; p.hStdoutR = pp.out.a;
    p.tag = opt.tag; p.cwd = opt.cwd;
    p.startTime = (long)time(NULL);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_procs.push_back(p);
    }
    LogInfo("[proc] 已启动 %s pid=%ld inGroup=%d pipes=%d tag=%s cwd=%s",
            exe.c_str(), p.pid, p.inGroup, opt.with_pipes ? 1 : 0,
            p.tag.c_str(), p.cwd.c_str());
    return p;
}

bool Terminate(Proc& p) {
    if (p.pid > 0) { kill(p.pid, SIGKILL); }
    std::lock_guard<std::mutex> lk(g_mtx);
    p.state = PS_Exited; p.exitCode = 0;
    LogInfo("[proc] kill pid=%ld（主动终止）", p.pid);
    return true;
}

bool TerminateAll() {
    plat::KillTree();
    std::lock_guard<std::mutex> lk(g_mtx);
    for (auto& p : g_procs) p.state = PS_Exited;
    g_terminated = true;
    LogInfo("[proc] KillTree 统一终止整棵子进程树");
    return true;
}

// 读 /proc/<pid>/stat 里的父进程号（comm 字段可能含空格/括号，从最后一个 ')' 之后解析）。
static long parentOfPid(long pid) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%ld/stat", pid);
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n == 0) return 0;
    buf[n] = '\0';
    char* rp = strrchr(buf, ')');
    if (!rp) return 0;
    char* p = rp + 1;
    while (*p == ' ') ++p;
    // state
    while (*p && *p != ' ') ++p;
    while (*p == ' ') ++p;
    return atol(p);
}

// 收集 root 及其全部子孙 pid（自上而下）。
static std::vector<long> collectTree(long root) {
    std::vector<long> tree;
    tree.push_back(root);
    for (size_t i = 0; i < tree.size(); ++i) {
        const long cur = tree[i];
        DIR* d = opendir("/proc");
        if (!d) break;
        struct dirent* de;
        while ((de = readdir(d)) != nullptr) {
            if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
            const long pid = atol(de->d_name);
            if (pid <= 0) continue;
            if (parentOfPid(pid) == cur) tree.push_back(pid);
        }
        closedir(d);
    }
    return tree;
}

// TerminateTree 终止 pid 及其所有子孙（先子孙后本体）。
bool TerminateTree(long pid) {
    if (pid <= 0) return false;
    const std::vector<long> tree = collectTree(pid);
    bool ok = false;
    for (size_t i = tree.size(); i > 0; --i) {
        if (kill(tree[i - 1], SIGKILL) == 0) ok = true;
    }
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (auto& r : g_procs) {
            if (r.pid == pid) { r.state = PS_ExitedAbnormal; r.exitCode = 1; break; }
        }
    }
    LogInfo("[proc] TerminateTree pid=%ld 连同 %u 个子孙进程一并终止 ok=%d",
            pid, (unsigned)(tree.size() - 1), ok ? 1 : 0);
    return ok;
}

void Shutdown() {
    if (!g_monitor.joinable()) {
        LogInfo("[proc] Shutdown 幂等：已清理过，直接返回");
        return;
    }
    g_monitorStop = true;
    if (g_monitor.joinable()) g_monitor.join();
    plat::Shutdown();
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (auto& p : g_procs) Close(p);
        g_procs.clear();
    }
    LogInfo("[proc] Shutdown 完成（监视线程已停，子进程树已清理）");
}

std::string QueryInfo(const Proc& p) {
    std::string s = "pid=" + std::to_string(p.pid) + " " + p.exe;
    s += (p.state == PS_Running) ? "  运行中" : (p.state == PS_Exited ? "  已退出(正常)" : "  已退出(异常)");
    s += p.inGroup ? "  [在进程组内]" : "  [不在进程组内]";
    if (p.state != PS_Running) s += " 退出码=" + std::to_string(p.exitCode);
    return s;
}

bool IsInGroup(long pid) { return plat::IsInGroup(pid); }

bool WriteTo(Proc& p, const void* data, size_t len) {
    plat::Proc pp; pp.in.a = p.hStdinW; pp.pid = p.pid;
    return plat::WriteTo(pp, std::string((const char*)data, len));
}
bool WriteTo(Proc& p, const std::string& data) { return WriteTo(p, data.data(), data.size()); }

bool ReadFrom(Proc& p, std::string& out, bool waitForData, long maxWaitMs) {
    plat::Proc pp; pp.out.a = p.hStdoutR; pp.pid = p.pid;
    return plat::ReadFrom(pp, out, waitForData, maxWaitMs);
}
// POSIX 侧 stderr 已并入 stdout（没有单独管道）⇒ 读 stderr 恒失败。
bool ReadStderrFrom(Proc& p, std::string& out, bool waitForData, long maxWaitMs) {
    (void)p; (void)out; (void)waitForData; (void)maxWaitMs;
    return false;
}

void Close(Proc& p) {
    plat::Proc pp; pp.pid = p.pid; pp.in.a = p.hStdinW; pp.out.a = p.hStdoutR;
    plat::ClosePipes(pp);
    p.hStdinW = NULL; p.hStdoutR = NULL; p.hStderrR = NULL;
}

const std::vector<Proc>& List() { return g_procs; }
void ClearList() { std::lock_guard<std::mutex> lk(g_mtx); g_procs.clear(); }
std::vector<std::string> StatusList() {
    std::vector<std::string> rows;
    std::lock_guard<std::mutex> lk(g_mtx);
    for (auto& p : g_procs) {
        const char* st = (p.state == PS_Running) ? "运行中" : (p.state == PS_Exited ? "已退出(正常)" : "已退出(异常)");
        rows.push_back("pid=" + std::to_string(p.pid) + " " + p.exe + "  " + st +
                       (p.inGroup ? "  [在进程组内]" : "  [不在进程组内]") +
                       " 退出码=" + std::to_string(p.exitCode));
    }
    return rows;
}
void SetExitCallback(ExitCallback cb) { g_exitCb = cb; }

// ---- 运行中子程序查询（按 tag 分组）----
// 已退出记录保留最近 kKeepExited 条（供查退出码），更早的关管道并移除，避免 fd 泄漏。
static const size_t kKeepExited = 50;

// 清理已退出的历史记录（须在独占锁内调用）：保留最近 keep 条，其余关句柄移除。
static void pruneExitedLocked(size_t keep) {
    size_t kept = 0;
    for (size_t i = g_procs.size(); i > 0; --i) {
        Proc& p = g_procs[i - 1];
        if (p.state == PS_Running) continue;
        if (kept < keep) { kept++; continue; }
        Close(p);
        g_procs.erase(g_procs.begin() + (i - 1));
    }
}

// WaitExit 等待 p 退出（timeout_ms=0xFFFFFFFF 无限等）。true=已退出，false=超时仍在跑。
bool WaitExit(Proc& p, unsigned long timeout_ms, unsigned long* exit_code) {
    if (p.pid <= 0) return false;
    const unsigned long deadline_ms = timeout_ms;
    const unsigned long step_ms = 50;
    unsigned long waited = 0;
    for (;;) {
        int st = 0;
        pid_t r = waitpid((pid_t)p.pid, &st, WNOHANG);
        if (r == (pid_t)p.pid) {
            long code = WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 1 : 1);
            if (exit_code) *exit_code = (unsigned long)code;
            std::lock_guard<std::mutex> lk(g_mtx);
            p.state = (code == 0) ? PS_Exited : PS_ExitedAbnormal;
            p.exitCode = code;
            for (auto& r2 : g_procs) {
                if (r2.pid == p.pid) { r2.state = p.state; r2.exitCode = code; break; }
            }
            return true;
        }
        if (r < 0) {
            // 子进程已被监控线程 waitpid 回收：回查登记表取已记录的退出状态。
            std::lock_guard<std::mutex> lk(g_mtx);
            for (auto& r2 : g_procs) {
                if (r2.pid == p.pid && r2.state != PS_Running) {
                    if (exit_code) *exit_code = (unsigned long)r2.exitCode;
                    p.state = r2.state; p.exitCode = r2.exitCode;
                    return true;
                }
            }
            return false;
        }
        if (deadline_ms != 0xFFFFFFFFUL && waited >= deadline_ms) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(step_ms));
        waited += step_ms;
    }
}

// ListRunningByTag 列出 tag 匹配且仍在运行的子进程。
std::vector<Proc> ListRunningByTag(const std::string& tag) {
    std::vector<Proc> out;
    std::lock_guard<std::mutex> lk(g_mtx);
    pruneExitedLocked(kKeepExited);
    for (auto& p : g_procs) {
        if (p.state != PS_Running) continue;
        if (p.tag != tag) continue;
        out.push_back(p);
    }
    return out;
}

// StartTimeText 启动时间 → 本地时间文本。
std::string StartTimeText(const Proc& p) {
    if (p.startTime <= 0) return "";
    time_t t = (time_t)p.startTime;
    struct tm lt;
    localtime_r(&t, &lt);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &lt);
    return std::string(buf);
}

// FindByPid 按 pid 查子进程（含已退出的记录）。
bool FindByPid(long pid, Proc* out) {
    if (!out) return false;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (auto& p : g_procs) {
            if (p.pid == pid) { *out = p; found = true; break; }
        }
    }
    return found;
}

std::vector<std::string> GetRows() {
    std::vector<std::string> rows;
    rows.push_back("主进程 pid=" + std::to_string((long)getpid()) + "  AUMID=com.procgroup.demo");
    if (g_terminated) rows.push_back("【已统一终止整棵子进程树 —— 窗口仍保持运行】");
    std::lock_guard<std::mutex> lk(g_mtx);
    for (auto& p : g_procs)
        rows.push_back("子进程 pid=" + std::to_string(p.pid) + "  " +
                       (plat::IsInGroup(p.pid) ? "[在进程组内]" : "[不在进程组内]"));
    return rows;
}

// ListChildPids 列出本进程的全部直接子进程 pid。
// POSIX 恒空：宿主与 computeruse sidecar 的自身防护只在 Windows 侧生效（sidecar 是 Win32 实现）。
std::vector<unsigned int> ListChildPids() { return {}; }

} // namespace proc (Linux)
