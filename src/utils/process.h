// utils/process.h — 通用子进程管理模块（跨平台）
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace proc {

// 启动选项：所有行为差异集中在此结构，调用方不写平台/行为分支。
struct StartOptions {
    bool join_job = true;   // 加入统一 Job / 进程组（父进程退出时整棵树被清理）
    bool with_pipes = true; // 建 stdin/stdout 管道（false = 不接管标准流）
    // stderr 单独建管道（true）还是并入 stdout（false = 历史行为，默认）。
    // 用途：stdout 跑二进制协议（NDJSON）时，stderr 的日志行会污染协议帧 ⇒ 必须拆开。
    // ⚠️ 平台差异：Windows 生效；POSIX 的 spawn 固定「stderr 并入 stdout」⇒ 该开关在 POSIX 无效。
    bool split_stderr = false;
    std::string tag;        // 业务标签（如会话 id），用于按组查询运行中的子程序
    std::string cwd;        // 工作目录（空 = 继承父进程当前目录）
};

/// 子进程环境变量提供者：往 out 里写要**覆盖或追加**的环境变量（键名用大写）。
/// 每次起子进程前调用一次；不注册 provider = 子进程继承父进程环境（原行为）。
using EnvProvider = std::function<void(std::map<std::string, std::string>* out)>;

/// 环境变量保留键：PATH 前置目录列表（Windows 用 ';'、POSIX 用 ':' 分隔）。
/// proc 层把它与**父进程完整 PATH** 合并成最终 PATH（前置段在前），该键本身不传给子进程。
/// 不变式：子进程 PATH 必须 ⊇ 父进程 PATH —— runtime/skill 注入只做加法，不做替换。
inline constexpr const char* kEnvPathPrepend = "PATH_PREPEND";

/// 注册环境变量提供者（全局一个；后注册的覆盖先注册的）。
void SetEnvProvider(EnvProvider p);

/// 解析可执行文件路径：带路径分隔符 ⇒ 原样返回；否则**按 memoc 段逐目录查找**
/// （Windows 再试 .exe/.com）：shim → 激活版本 → ~/.local/bin → ~/.skillhub，
/// 找不到才回落系统 PATH。用途：CreateProcessW 的 lpApplicationName 不搜 PATH，裸命令名必须自己解析。
std::string ResolveExePath(const std::string& exe);

/// ListChildPids 列出本进程的**直接**子进程 pid（Windows: Toolhelp 快照；POSIX 恒空）。
///
/// 用途：宿主把自己的 pid 与子进程 pid 名单交给 computeruse sidecar（自身防护闸），
/// 让 sidecar 不许操控这些进程。
/// ⚠️ 只取**直接**子进程 —— 递归会把 sidecar 自己起的被测程序也圈进去，
/// 而被测程序正是要操作的对象，那样自动化会全废。
std::vector<unsigned int> ListChildPids();

}  // namespace proc

#ifdef _WIN32
#include <windows.h>

namespace proc {
enum ProcState { PS_Running = 0, PS_Exited, PS_ExitedAbnormal };
struct Proc {
    DWORD  pid      = 0;
    HANDLE hProcess = NULL, hThread = NULL;
    HANDLE hStdinW  = NULL, hStdoutR = NULL, hStderrR = NULL;
    bool   inJob    = false;
    std::wstring exe;
    ProcState state    = PS_Running;
    DWORD     exitCode = 0;
    FILETIME  startTime = {0,0}, exitTime = {0,0};
    std::string tag;   // 业务标签（见 StartOptions::tag）
    std::string cwd;   // 启动时的工作目录
};
using ExitCallback = void (*)(const Proc& p, DWORD exitCode, bool abnormal);
// Init 初始化进程组管理（jobName 为 Job 名）；Shutdown 终止整棵树并释放资源。
// 两者都是幂等的：重复调用安全（第二次直接返回，不重建 Job / 不重复杀树）。
bool Init(const wchar_t* jobName = L"ProcGroup.Job");
void Shutdown();
void SetLogFile(const wchar_t* path);
void LogInfo(const wchar_t* fmt, ...);
void LogWarn(const wchar_t* fmt, ...);
void LogError(const wchar_t* fmt, ...);
/// 注册子进程环境变量提供者（见文件头的 EnvProvider）；起子进程前调用它。
void SetEnvProvider(EnvProvider p);
// Start 启动 exe（args 为命令行）。opt 决定是否入 Job、是否建管道、tag、cwd。
Proc Start(const std::wstring& exe, const std::wstring& args, const StartOptions& opt);
/// StartU8 用 UTF-8 字符串启动子进程：跨平台唯一入口，Windows 内部转宽字符，POSIX 直传。
Proc StartU8(const std::string& exe, const std::string& args, const StartOptions& opt);
bool Terminate(Proc& p);
bool TerminateAll();
// TerminateTree 终止 pid 及其**所有子孙进程**（先子孙后本体）。
// 用于「超时就杀掉」——只杀本体会留下它启动的子进程继续跑，等于没杀干净。
bool TerminateTree(long pid);
std::wstring QueryInfo(const Proc& p);
bool IsInJob(DWORD pid);
bool WriteTo(Proc& p, const void* data, DWORD len);
bool WriteTo(Proc& p, const std::string& data);
bool ReadFrom(Proc& p, std::string& out, bool waitForData = false, DWORD maxWaitMs = 3000);
/// 读子进程 stderr（Windows 单独管道；POSIX 未单独建管道 ⇒ 恒返回 false）。
/// 用途：很多版本命令把版本打在 stderr（java -version / javac -version）。
bool ReadStderrFrom(Proc& p, std::string& out, bool waitForData = false, DWORD maxWaitMs = 3000);
void Close(Proc& p);
const std::vector<Proc>& List();
void ClearList();
std::vector<std::wstring> StatusList();
void SetExitCallback(ExitCallback cb);
// WaitExit 等待 p 退出（timeout_ms = 0xFFFFFFFF 表示无限等）。
// 返回 true = 已退出（exit_code 回填退出码）；false = 超时未退出（进程仍在跑）。
bool WaitExit(Proc& p, unsigned long timeout_ms, unsigned long* exit_code);
// ListRunningByTag 列出 tag 匹配且仍在运行的子进程（顺带清掉已退出的历史记录）。
std::vector<Proc> ListRunningByTag(const std::string& tag);
// FindByPid 按 pid 查子进程（找到返回 true 并填充 out；含已退出的记录）。
bool FindByPid(long pid, Proc* out);
// StartTimeText 启动时间 → 本地时间文本 "YYYY-MM-DD HH:MM:SS"（无值返回空串）。
std::string StartTimeText(const Proc& p);
// GetRows 汇总「主进程 + 在册子进程 + node 孙进程」的一行式状态文本（exec 的 get_status 用）。
std::vector<std::wstring> GetRows();
} // namespace proc

#else // ---------- Linux / macOS ----------

namespace proc {
enum ProcState { PS_Running = 0, PS_Exited, PS_ExitedAbnormal };
struct Proc {
    long pid = 0;                    // 进程 ID（0 = 无效/创建失败）
    void* hStdinW  = NULL;           // 写子进程 stdin（with_pipes=true 时有效）
    void* hStdoutR = NULL;           // 读子进程 stdout
    void* hStderrR = NULL;           // 读子进程 stderr
    bool  inGroup  = false;          // 是否已加入统一进程组
    std::string exe;
    ProcState state    = PS_Running;
    long      exitCode = 0;
    long      startTime = 0;         // 启动时刻（time_t）
    std::string tag;                 // 业务标签（见 StartOptions::tag）
    std::string cwd;                 // 启动时的工作目录
};
using ExitCallback = void (*)(const Proc& p, long exitCode, bool abnormal);

// ---- 模块生命周期 ----
// Init 初始化进程组管理与监视线程；Shutdown 停监视线程、清理整棵子进程树并关闭句柄。
// 两者都是幂等的：重复调用安全（第二次直接返回）。
bool Init();
void Shutdown();

// ---- 独立日志（UTF-8，写 process.log）----
void SetLogFile(const char* path);
void LogInfo(const char* fmt, ...);
void LogWarn(const char* fmt, ...);
void LogError(const char* fmt, ...);
/// 注册子进程环境变量提供者（见文件头的 EnvProvider）；起子进程前调用它。
void SetEnvProvider(EnvProvider p);

// ---- 运行任意子程序 ----
// Start 启动 exe（args 为命令行）。opt 决定是否入进程组、是否建管道、tag、cwd。
Proc Start(const std::string& exe, const std::string& args, const StartOptions& opt);
/// StartU8 用 UTF-8 字符串启动子进程：跨平台唯一入口（POSIX 与 Start 同签名，此处保持调用口径一致）。
Proc StartU8(const std::string& exe, const std::string& args, const StartOptions& opt);

// ---- 中止 ----
// TerminateAll 以 kill(-pgid, SIGKILL) 杀掉整棵进程树。
bool Terminate(Proc& p);
bool TerminateAll();
// TerminateTree 终止 pid 及其**所有子孙进程**（先子孙后本体）。
// 用于「超时就杀掉」——只杀本体会留下它启动的子进程继续跑，等于没杀干净。
bool TerminateTree(long pid);

// ---- 获取信息 ----
// IsInGroup 判断指定 pid 是否在统一进程组内。
std::string QueryInfo(const Proc& p);
bool IsInGroup(long pid);

// ---- 通信 ----
// WriteTo 写 p 的 stdin（data 为缓冲区，len 为字节数）；ReadFrom 读 stdout 到 out，
// waitForData=true 时等待数据，maxWaitMs 为最长等待毫秒。
bool WriteTo(Proc& p, const void* data, size_t len);
bool WriteTo(Proc& p, const std::string& data);
bool ReadFrom(Proc& p, std::string& out, bool waitForData = false, long maxWaitMs = 3000);
/// 读子进程 stderr（POSIX 未单独建 stderr 管道 ⇒ 恒返回 false；stderr 已并入 stdout）。
bool ReadStderrFrom(Proc& p, std::string& out, bool waitForData = false, long maxWaitMs = 3000);

// ---- 句柄清理 ----
void Close(Proc& p);

// ---- 管理列表 / 状态 ----
const std::vector<Proc>& List();
void ClearList();
std::vector<std::string> StatusList();
void SetExitCallback(ExitCallback cb);
// WaitExit 等待 p 退出（timeout_ms = 0xFFFFFFFF 表示无限等）。
// 返回 true = 已退出（exit_code 回填退出码）；false = 超时未退出（进程仍在跑）。
bool WaitExit(Proc& p, unsigned long timeout_ms, unsigned long* exit_code);
// ListRunningByTag 列出 tag 匹配且仍在运行的子进程（顺带清掉已退出的历史记录）。
std::vector<Proc> ListRunningByTag(const std::string& tag);
// FindByPid 按 pid 查子进程（找到返回 true 并填充 out；含已退出的记录）。
bool FindByPid(long pid, Proc* out);
// StartTimeText 启动时间 → 本地时间文本 "YYYY-MM-DD HH:MM:SS"（无值返回空串）。
std::string StartTimeText(const Proc& p);

// GetRows 汇总「主进程 + 在册子进程」的一行式状态文本（exec 的 get_status 用）。
std::vector<std::string> GetRows();
} // namespace proc

#endif // _WIN32
