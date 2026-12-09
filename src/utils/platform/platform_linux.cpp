// platform_linux.cpp —— 跨平台接口的 Linux/macOS 实现
//  进程组(setpgid) + fork/exec + pipe()
//  子进程树：所有 joinGroup 子进程加入同一个进程组，KillTree 用 kill(-pgid, SIGKILL) 杀整树。
#include "platform.h"
#include <unistd.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <signal.h>
#include <fcntl.h>
#include <cstdio>
#include <cstdarg>
#include <ctime>
#include <climits>
#include <vector>
#include <cstring>
#include <cstdlib>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace plat {

// ================= 跨平台日志 =================
static std::string g_logPath;
void SetLogFile(const std::string& path) { g_logPath = path; }

static void WriteLog(const char* level, const char* fmt, va_list a) {
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, a);
    time_t t = time(NULL); struct tm lt; localtime_r(&t, &lt);
    char head[64];
    snprintf(head, sizeof(head), "[%02d:%02d:%02d] [%s] ", lt.tm_hour, lt.tm_min, lt.tm_sec, level);
    std::string line = std::string(head) + buf;
    std::string p = g_logPath.empty() ? (ExeDir() + "process.log") : g_logPath;
    FILE* f = fopen(p.c_str(), "ab");
    if (!f) return;
    fwrite(line.data(), 1, line.size(), f);
    fwrite("\n", 1, 1, f);
    fclose(f);
}
void LogInfo (const char* fmt, ...) { va_list a; va_start(a, fmt); WriteLog("INFO",  fmt, a); va_end(a); }
void LogWarn (const char* fmt, ...) { va_list a; va_start(a, fmt); WriteLog("WARN",  fmt, a); va_end(a); }
void LogError(const char* fmt, ...) { va_list a; va_start(a, fmt); WriteLog("ERROR", fmt, a); va_end(a); }

// ================= 路径 =================
std::string SelfExe() {
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(NULL, &size);
    std::string buf(size, 0);
    if (_NSGetExecutablePath(&buf[0], &size) != 0) return "";
    char resolved[PATH_MAX];
    if (realpath(buf.c_str(), resolved)) return resolved;
    return buf;
#else
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return "";
    buf[n] = '\0';
    return buf;
#endif
}
std::string ExeDir() {
    std::string s = SelfExe();
    size_t p = s.find_last_of('/');
    return (p == std::string::npos) ? "./" : s.substr(0, p + 1);
}

// ================= 子进程树（进程组） =================
static pid_t g_pgid = 0;   // 统一进程组 id（第一个 joinGroup 子进程的 pid）

bool Init() { g_pgid = 0; LogInfo("[plat] 进程组模式已初始化"); return true; }

void KillTree() {
    if (g_pgid > 0) { kill(-g_pgid, SIGKILL); LogInfo("[plat] KillTree：kill(-%ld, SIGKILL) 已发送", (long)g_pgid); }
}

void Shutdown() {
    KillTree();
    g_pgid = 0;
    LogInfo("[plat] Shutdown：进程组已清理");
}

bool IsInGroup(long pid) {
    if (g_pgid <= 0) return false;
    pid_t pg = getpgid((pid_t)pid);
    return pg == g_pgid;
}

// ================= 启动（fork + execvp + pipe） =================
namespace {

// 两根管道：父写子读（inR/inW）+ 子写父读（outR/outW）。父端设 CLOEXEC 防泄漏。
struct PipePair { int inR = -1, inW = -1, outR = -1, outW = -1; };

bool makePipes(PipePair& pp) {
    int p1[2], p2[2];
    if (pipe(p1) != 0 || pipe(p2) != 0) { LogError("[plat] pipe() 失败"); return false; }
    pp.inR = p1[0]; pp.inW = p1[1]; pp.outR = p2[0]; pp.outW = p2[1];
    fcntl(pp.outR, F_SETFD, FD_CLOEXEC);
    fcntl(pp.inW, F_SETFD, FD_CLOEXEC);
    return true;
}

std::vector<char*> buildArgv(const std::string& exe, const std::vector<std::string>& args) {
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(exe.c_str()));
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(NULL);
    return argv;
}

// 子进程侧：重定向标准流（0=stdin 读，1/2=stdout 写）→ 加入（或创建）进程组 → execvp。
// exec 失败必须 _exit(127)，不能返回（回到父进程逻辑会造成双份执行）。
[[noreturn]] void runChild(const std::string& exe, std::vector<char*>& argv,
                           bool withPipes, const PipePair& pp, bool joinGroup,
                           const std::string& cwd,
                           const std::vector<std::pair<std::string, std::string>>& env) {
    if (!cwd.empty()) { if (chdir(cwd.c_str()) != 0) _exit(126); }
    for (const auto& kv : env) setenv(kv.first.c_str(), kv.second.c_str(), 1);
    if (withPipes) {
        dup2(pp.inR, 0); dup2(pp.outW, 1); dup2(pp.outW, 2);
        if (pp.inR > 2) close(pp.inR);
        if (pp.inW > 2) close(pp.inW);
        if (pp.outR > 2) close(pp.outR);
        if (pp.outW > 2) close(pp.outW);
    }
    if (joinGroup) setpgid(0, (g_pgid == 0) ? getpid() : g_pgid);
    execvp(exe.c_str(), &argv[0]);
    _exit(127);
}

}  // namespace

bool Spawn(const std::string& exe, const std::vector<std::string>& args,
           bool joinGroup, bool withPipes, Proc& out, const std::string& cwd,
           const std::vector<std::pair<std::string, std::string>>& env) {
    PipePair pp;
    if (withPipes && !makePipes(pp)) return false;
    std::vector<char*> argv = buildArgv(exe, args);

    const pid_t child = fork();
    if (child < 0) { LogError("[plat] fork 失败"); return false; }
    if (child == 0) runChild(exe, argv, withPipes, pp, joinGroup, cwd, env);

    if (withPipes) { close(pp.inR); close(pp.outW); }
    if (joinGroup) {
        setpgid(child, (g_pgid == 0) ? child : g_pgid);
        if (g_pgid == 0) g_pgid = child;
    }

    Proc p;
    p.pid = child; p.exe = exe;
    p.in.a  = (void*)(intptr_t)pp.inW;
    p.out.a = (void*)(intptr_t)pp.outR;
    p.inGroup = (joinGroup && IsInGroup(child));
    LogInfo("[plat] 已启动 %s pid=%ld inGroup=%d pipes=%d", exe.c_str(), p.pid, p.inGroup ? 1 : 0, withPipes ? 1 : 0);
    out = p;
    return true;
}

bool WriteTo(const Proc& p, const std::string& data) {
    int fd = (int)(intptr_t)p.in.a;
    if (fd < 0) return false;
    ssize_t n = write(fd, data.data(), data.size());
    return n == (ssize_t)data.size();
}

bool ReadFrom(const Proc& p, std::string& out, bool wait, long maxWaitMs) {
    int fd = (int)(intptr_t)p.out.a;
    if (fd < 0) return false;
    out.clear();
    fd_set fds; FD_ZERO(&fds); FD_SET(fd, &fds);
    struct timeval tv;
    tv.tv_sec = maxWaitMs / 1000; tv.tv_usec = (maxWaitMs % 1000) * 1000;
    struct timeval zero; zero.tv_sec = 0; zero.tv_usec = 0;
    int s = select(fd + 1, &fds, NULL, NULL, wait ? &tv : &zero);
    if (s <= 0) return false;
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf));
    if (n <= 0) return false;
    out.assign(buf, (size_t)n);
    return true;
}

void ClosePipes(Proc& p) {
    if (p.in.a)  { close((int)(intptr_t)p.in.a);  p.in.a  = NULL; }
    if (p.out.a) { close((int)(intptr_t)p.out.a); p.out.a = NULL; }
    if (p.pid > 0) { int st; waitpid((pid_t)p.pid, &st, WNOHANG); }
}

} // namespace plat
