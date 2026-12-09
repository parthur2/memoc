// platform.h —— 跨平台子进程树 + IPC + 路径/日志 统一接口
#pragma once
#include <string>
#include <vector>

namespace plat {

// ---------- 管道（Windows HANDLE / POSIX fd） ----------
struct Pipe {
    void* a = nullptr;   // Windows: HANDLE ; POSIX: (void*)(intptr_t)fd
    void* b = nullptr;
    bool valid() const { return a != nullptr; }
};

// ---------- 一个子进程 ----------
struct Proc {
    long   pid = 0;          // 进程号
    void*  handle = nullptr; // Windows: hProcess(HANDLE)；POSIX: 不用
    Pipe   in;               // 写端：喂给子进程 stdin
    Pipe   out;              // 读端：读子进程 stdout/stderr
    bool   inGroup = false;  // 是否已入 Job / 进程组
    std::string exe;         // 可执行文件路径（日志用）
};

// ---------- 初始化 / 销毁 ----------
// 初始化子进程树管理（Windows: 创建 Job + KILL_ON_JOB_CLOSE；POSIX: 无状态）。
bool Init();
// 销毁：终止整棵子进程树并释放资源。
void Shutdown();

// ---------- 启动 / 终止 ----------
// 启动 exe（参数 args）：joinGroup=true 加入 Job/进程组，withPipes=true 建 stdin/stdout 管道；
// cwd 非空时子进程以该目录为工作目录；env 非空时覆盖子进程同名环境变量。成功时填充 out 并返回 true。
bool Spawn(const std::string& exe,
           const std::vector<std::string>& args,
           bool joinGroup, bool withPipes, Proc& out,
           const std::string& cwd = "",
           const std::vector<std::pair<std::string, std::string>>& env = {});

// 强制终止整个子进程树（Windows: TerminateJobObject；POSIX: kill 整个进程组）。
void KillTree();

// 查询某 pid 是否在当前 Job/进程组内。
bool IsInGroup(long pid);

// ---------- 通信（匿名管道） ----------
// WriteTo 向 p 的 stdin 写 data；ReadFrom 读 stdout 到 out，wait 为是否等待，maxWaitMs 为最长等待毫秒。
bool WriteTo(const Proc& p, const std::string& data);
bool ReadFrom(const Proc& p, std::string& out, bool wait, long maxWaitMs);
void ClosePipes(Proc& p);

// ---------- 路径 ----------
// ExeDir 返回可执行文件所在目录（带尾部分隔符）；SelfExe 返回可执行文件完整路径。
std::string ExeDir();
std::string SelfExe();

// ---------- 日志（跨平台：时间戳 + 分级 + 文件） ----------
void SetLogFile(const std::string& path);
void LogInfo (const char* fmt, ...);
void LogWarn (const char* fmt, ...);
void LogError(const char* fmt, ...);

} // namespace plat
