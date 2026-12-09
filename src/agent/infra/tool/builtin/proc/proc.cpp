// builtin/proc/proc.cpp —— 内置子程序工具实现（proc_run / proc_kill / proc_status / proc_list）
// 底层统一走 utils/process 的 proc::Start（Job 统一管理 + 管道 + 监控线程），
// 本模块负责工具语义：参数解析、后台抽管、等待/超时、进程列表归一。
#include "infra/tool/builtin/proc/proc.h"

#include "infra/entity/tool_result.h"
#include "infra/tool/builtin/proc/proc_slot.h"
#include "support/json_mini.h"
#include "support/text_util.h"

#include "../../../../../utils/process.h"
#include "../../../../../utils/support/path_util.h"
#include "../../../../../utils/support/thread_guard.h"
#include "../../../../../utils/support/warn_log.h"

#include <chrono>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace agent::infra::builtin::proc {

namespace {

// ---- shell 退出码语义 ----
// 「没匹配到」的约定退出码：grep / findstr / find / dir 找不到时都返回 1（不是失败）。
constexpr unsigned long kNoResultExitCode = 1;
// 「命令不存在」的退出码：sh 返回 127；cmd.exe 多数版本返回 1，
// 只靠退出码认不出来（cmd 对未知命令返回 1），所以还要看 shell 自己的报错文本。
constexpr unsigned long kCommandNotFoundExitCodePosix = 127;

// shell 的「命令不存在」报错文本特征（各语言版本都覆盖）。
// Windows：'head' 不是内部或外部命令 / 'head' is not recognized as an internal or external command
// POSIX：sh: 1: head: not found
bool looksLikeCommandNotFound(const std::string& out) {
    return out.find("不是内部或外部命令") != std::string::npos ||
           out.find("is not recognized as an internal or external command") != std::string::npos ||
           out.find(": not found") != std::string::npos;
}

// 命令行按空白 / 管道 / 连接符 / 重定向符切出的 token 列表。
std::vector<std::string> splitCmdTokens(const std::string& cmd) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : cmd) {
        const bool sep = c == ' ' || c == '\t' || c == '|' || c == '&' || c == ';' ||
                         c == '>' || c == '<' || c == '(' || c == ')' || c == '"' || c == '\'';
        if (sep) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            continue;
        }
        cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// token 是否是给定的命令名（忽略路径前缀与 .exe 后缀）。
bool tokenIsCommand(const std::string& token, const std::string& name) {
    std::string t = token;
    const std::size_t sep = t.find_last_of("/\\");
    if (sep != std::string::npos) t = t.substr(sep + 1);
    if (t.size() > 4 && t.compare(t.size() - 4, 4, ".exe") == 0) t = t.substr(0, t.size() - 4);
    return t == name;
}

// shell 的「目标文件/目录不存在」报错文本特征。
// 与「没匹配到」区分开：findstr 找不到**内容**时退出码 1 且无输出(算没匹配到)，
// 但目标文件本身不存在时会打印 "Cannot open / 无法打开" —— 那是真错误，得报给模型。
bool looksLikeMissingTarget(const std::string& out) {
    return out.find("Cannot open") != std::string::npos ||
           out.find("无法打开") != std::string::npos;
}

// 本次退出是否属于「命令跑了但没匹配到」（白名单命令 + 退出码 1）。
// 白名单来自 agent yaml（shell_no_result_commands）：不配就不做这个区分。
bool isNoResultExit(const std::string& cmd, unsigned long code, const std::string& out,
                    const std::vector<std::string>& no_result_commands) {
    if (code != kNoResultExitCode || no_result_commands.empty()) return false;
    if (looksLikeMissingTarget(out)) return false;
    const auto tokens = splitCmdTokens(cmd);
    for (const auto& t : tokens) {
        for (const auto& n : no_result_commands) {
            if (tokenIsCommand(t, n)) return true;
        }
    }
    return false;
}

// ---- 槽位与输出收集见 infra/tool/proc_slot ----
using proc_slot::Slot;
std::shared_ptr<Slot> slotOf(unsigned long pid, bool create) {
    return proc_slot::of(pid, create);
}

// 抽干管道里已就绪的数据，追加到 slot（不阻塞）。
// 双写：内存槽位（proc_status 实时看）+ log_file（落盘给 file_read 读）；
// 两边写的是同一份已转 UTF-8 的文本，内存看到什么，文件里就是什么。
void drain(::proc::Proc& p, const std::shared_ptr<Slot>& slot) {
    for (;;) {
        std::string chunk;
        if (!::proc::ReadFrom(p, chunk, false, 0)) break;
        if (chunk.empty()) break;
        std::lock_guard<std::mutex> lk(slot->mu);
        const std::string text = proc_slot::append(slot.get(), chunk);
        if (slot->log_ofs.is_open()) {
            slot->log_ofs.write(text.data(), (std::streamsize)text.size());
            // 立刻落盘：不 flush 的话进程还活着时文件在磁盘上是空的，
            // 而"边跑边看日志"正是 log_file 存在的理由。
            slot->log_ofs.flush();
        }
    }
}

// 后台抽管线程：持续抽输出直到进程退出，记录退出码后结束。
// 不关句柄：句柄归 utils/process 的登记表统一回收（避免双关）。
void pump(::proc::Proc p, std::shared_ptr<Slot> slot) {
    for (;;) {
        drain(p, slot);
        unsigned long code = 0;
        if (::proc::WaitExit(p, 20, &code)) {
            drain(p, slot);
            {
                std::lock_guard<std::mutex> lk(slot->mu);
                slot->exit_code = code;
                slot->abnormal = (code != 0);
                slot->done = true;
            }
            proc_slot::closeLog(slot.get());
            return;
        }
    }
}

// ---- 平台差异收敛 ----
#ifdef _WIN32
std::string exeUtf8(const ::proc::Proc& p) { return memoc::util::wideToUtf8(p.exe); }
std::string wideToUtf8(const std::wstring& w) { return memoc::util::wideToUtf8(w); }
// Windows 的 CreateProcessW 在 lpApplicationName 非空时不做 PATH 搜索 → 统一走公共解析。
// 解析按**注入 PATH**（shim → 激活版本 → ~/.local/bin → ~/.skillhub）优先，
// 保证切版本对运行中的会话即时生效，且不被系统同名命令遮蔽。
std::string resolveExePath(const std::string& exe) {
    return ::proc::ResolveExePath(exe);
}
#else
std::string exeUtf8(const ::proc::Proc& p) { return p.exe; }
std::string resolveExePath(const std::string& exe) { return ::proc::ResolveExePath(exe); }
#endif

// 取文件名部分（程序 id）。
std::string fileNameOf(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return path;
    return path.substr(pos + 1);
}

// ---- JSON 输出（json_mini 只有解析器，序列化手写）----
std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if ((unsigned char)c < 0x20) {
                    char tmp[8];
                    snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned)(unsigned char)c);
                    out += tmp;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

std::string jstr(const std::string& s) { return "\"" + jsonEscape(s) + "\""; }
std::string jnum(long long v) { return std::to_string(v); }
std::string jbool(bool v) { return v ? "true" : "false"; }

// ---- 参数取值 ----
std::string argStr(const json_mini::Value& args, const char* key) {
    const json_mini::Value* v = args.get(key);
    return v ? v->asString() : std::string();
}
double argNum(const json_mini::Value& args, const char* key, double def) {
    const json_mini::Value* v = args.get(key);
    return v ? v->asNumber(def) : def;
}
bool argBool(const json_mini::Value& args, const char* key, bool def) {
    const json_mini::Value* v = args.get(key);
    if (!v) return def;
    if (v->type == json_mini::Value::Bool) return v->b;
    if (v->type == json_mini::Value::Number) return v->num != 0;
    return def;
}

// ---- 统一启动 ----
struct StartOutcome {
    bool ok = false;
    std::string error;
    unsigned long pid = 0;
    bool exited = false;           // 等待期内是否已退出
    bool timed_out = false;        // 等待期内是否超时
    bool killed_on_timeout = false;// 超时后是否已把该进程及其子孙一并终止
    bool out_truncated = false;    // 输出是否因超限被截断（更早的已丢弃）
    unsigned long exit_code = 0;
    std::string output;
    std::string exe;
    std::string cwd;
    std::string start_time;
    std::string log_path;          // log_file 绝对路径（空 = 没落盘）
};

// 解析 log_file：相对路径以进程 cwd 为基准解析成绝对路径；
// 再校验它必须落在 project_dir 内（与 file_write 同一约束，防止日志写到项目外）。
bool resolveLogPath(const std::string& log_in, const std::string& cwd,
                    const std::string& project_dir, std::string* abs, std::string* err) {
    if (log_in.empty()) { *err = "log_file empty"; return false; }
    const std::string base = cwd.empty() ? project_dir : cwd;
    const std::string resolved = memoc::util::resolvePath(log_in, base);
    if (!project_dir.empty() &&
        !memoc::util::resolveUnderRoot(resolved, project_dir, abs, err)) return false;
    *abs = resolved;
    return true;
}

// 打开 log_file：相对路径按 cwd 解析，且必须落在 project_dir 内。
// 出错 ⇒ err 已填（原文照旧），返回 false（调用方不启动进程）。
bool openLogFile(const AgentContext& ctx, const std::string& log_file_in, const std::string& cwd,
                 std::string* log_abs, std::ofstream* log_ofs, std::string* err) {
    if (log_file_in.empty()) return true;
    std::string e;
    if (!resolveLogPath(log_file_in, cwd, ctx.project_dir, log_abs, &e)) {
        *err = "log_file 非法: " + e;
        return false;
    }
    if (!memoc::util::ensureParentDir(*log_abs)) {
        *err = "log_file 父目录创建失败: " + *log_abs;
        return false;
    }
    if (!proc_slot::prepareLog(*log_abs, log_ofs)) {
        *err = "log_file 打开失败: " + *log_abs;
        return false;
    }
    return true;
}

// 登记槽位：进程信息 + 输出保留上限 + 日志文件句柄。
void fillSlot(const std::shared_ptr<Slot>& slot, const ::proc::Proc& p, const AgentContext& ctx,
              const std::string& exe_path, const std::string& cwd, const std::string& label,
              const std::string& log_abs, std::ofstream& log_ofs) {
    std::lock_guard<std::mutex> lk(slot->mu);
    slot->exe = exe_path;
    slot->cwd = cwd;
    slot->label = label;
    slot->start_time = ::proc::StartTimeText(p);
    // 输出保留上限：ctx 优先（registry 可配），<=0 用缺省 64KB。
    slot->out_limit = proc_slot::limitOf(ctx);
    if (!log_abs.empty()) {
        slot->log_path = log_abs;
        slot->log_ofs = std::move(log_ofs);
    }
}

// 启动 exe：建 slot、登记信息、起后台抽管线程。label 记业务描述（如实际命令行）。
// log_file 非空时输出**同时**落盘（管道仍然照抽 → proc_status 照样能拿实时输出）。
StartOutcome spawnProcess(const AgentContext& ctx, const std::string& exe,
                          const std::string& args, const std::string& cwd_in,
                          const std::string& label, const std::string& log_file_in,
                          std::shared_ptr<Slot>* slot_out) {
    StartOutcome o;
    if (exe.empty()) { o.error = "exe empty"; return o; }
    const std::string cwd = cwd_in.empty() ? ctx.project_dir : cwd_in;
    const std::string exe_path = resolveExePath(exe);

    // 日志文件先开：开不了就别启动进程（不留一个没日志的野进程）。
    std::string log_abs;
    std::ofstream log_ofs;
    if (!openLogFile(ctx, log_file_in, cwd, &log_abs, &log_ofs, &o.error)) return o;
    ::proc::StartOptions opt;
    opt.join_job = true;
    opt.with_pipes = true;
    opt.tag = ctx.session_id;
    opt.cwd = cwd;
    ::proc::Proc p = ::proc::StartU8(exe_path, args, opt);
    if (p.pid == 0) { o.error = "启动失败: " + exe_path; return o; }

    auto slot = slotOf((unsigned long)p.pid, true);
    fillSlot(slot, p, ctx, exe_path, cwd, label, log_abs, log_ofs);
    // 后台抽管线程：进程退出前持续抽干管道（否则子进程写满缓冲会阻塞）。
    std::thread([p, slot]() {
        // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
        memoc::util::thread_guard::Context gctx;
        gctx.module = "proc_pump";
        gctx.detail = "pid=" + std::to_string(p.pid);
        memoc::util::thread_guard::run(gctx, [p, slot]() { pump(p, slot); },
            [](const std::string& module, const std::string& what) {
                memoc::util::logWarn("子进程抽管线程异常已兜住（进程未崩）: module=" +
                                     module + " : " + what);
            });
    }).detach();

    o.pid = (unsigned long)p.pid;
    o.exe = exe_path;
    o.cwd = cwd;
    o.start_time = slot->start_time;
    o.log_path = log_abs;
    o.ok = true;
    if (slot_out) *slot_out = slot;
    return o;
}

// 等待 slot 完成。timeout_ms <= 0 表示无限等；超时只回填当前输出并置 timed_out。
// 终止动作由 startProcess 统一做——超时就该杀掉，否则等于没超时。
void waitForSlot(const std::shared_ptr<Slot>& slot, long long timeout_ms,
                 StartOutcome* o) {
    const bool infinite = (timeout_ms <= 0);
    const auto deadline = std::chrono::steady_clock::now() +
                         std::chrono::milliseconds(infinite ? 0 : timeout_ms);
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(slot->mu);
            if (slot->done) {
                o->exited = true;
                o->exit_code = slot->exit_code;
                o->output = slot->out;
                o->out_truncated = slot->out_truncated;
                return;
            }
        }
        if (!infinite && std::chrono::steady_clock::now() >= deadline) {
            std::lock_guard<std::mutex> lk(slot->mu);
            o->timed_out = true;
            o->output = slot->out;
            o->out_truncated = slot->out_truncated;
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// 启动 exe 并按 wait/timeout 等待。
// 超时即杀：终止该进程及其所有子孙进程（超时的意义就在这——留着它等于没超时）。
StartOutcome startProcess(const AgentContext& ctx, const std::string& exe,
                          const std::string& args, const std::string& cwd_in,
                          bool wait, long long timeout_ms, const std::string& label,
                          const std::string& log_file) {
    std::shared_ptr<Slot> slot;
    StartOutcome o = spawnProcess(ctx, exe, args, cwd_in, label, log_file, &slot);
    if (!o.ok) return o;
    if (wait && slot) waitForSlot(slot, timeout_ms, &o);
    if (o.timed_out) {
        ::proc::TerminateTree((long)o.pid);
        o.killed_on_timeout = true;
    }
    return o;
}

// ---- 进程信息归一 ----
ProcInfo toInfo(const ::proc::Proc& p) {
    ProcInfo info;
    info.pid = (long long)p.pid;
    const std::string exe = exeUtf8(p);
    info.proc_id = fileNameOf(exe);
    info.exe_path = exe;
    info.cwd = p.cwd;
    info.start_time = ::proc::StartTimeText(p);
    info.running = (p.state == ::proc::PS_Running);
    info.state = (p.state == ::proc::PS_Running) ? "运行中"
               : (p.state == ::proc::PS_Exited ? "已退出(正常)" : "已退出(异常)");
    info.exit_code = (long long)p.exitCode;
    return info;
}

// 查某 pid 的 slot（限当前会话 tag 才允许操作）。
std::shared_ptr<Slot> findSlot(unsigned long pid) { return slotOf(pid, false); }

}  // namespace

// 🔴 工具定义（4 个 ToolDef 的大段描述文案）在 proc_defs.cpp —— 拆出只为压住 30KB 上限。

bool enabled() { return true; }

// ---- 单个工具的实现（每个一个函数，run 只做派发）----

// proc_run：启动子程序，按 wait/timeout 等待，返回 pid/退出码/输出。
// timeout_ms 不传 = 无限等；传了 = 最多等这么久（超时会终止该进程及其子进程）。
// log_file 非空 = 输出同时落盘（管道照抽，proc_status 仍能拿实时输出）。
ToolResult runProcRun(const AgentContext& ctx, const json_mini::Value& args) {
    ToolResult r;
    const std::string exe  = argStr(args, "exe");
    const std::string sargs = argStr(args, "args");
    const std::string cwd  = argStr(args, "cwd");
    const std::string logf = argStr(args, "log_file");
    const bool wait = argBool(args, "wait", true);
    const double tmo = argNum(args, "timeout_ms", 0);
    StartOutcome o = startProcess(ctx, exe, sargs, cwd, wait, (long long)tmo, exe, logf);
    if (!o.ok) { r.error = o.error; r.ok = false; return r; }
    std::string j = "{";
    j += "\"pid\":" + jnum((long long)o.pid) + ",";
    j += "\"exe\":" + jstr(o.exe) + ",";
    j += "\"cwd\":" + jstr(o.cwd) + ",";
    j += "\"start_time\":" + jstr(o.start_time) + ",";
    j += "\"log_file\":" + jstr(o.log_path) + ",";
    j += "\"exited\":" + jbool(o.exited) + ",";
    j += "\"timed_out\":" + jbool(o.timed_out) + ",";
    j += "\"killed\":" + jbool(o.killed_on_timeout) + ",";
    j += "\"output_truncated\":" + jbool(o.out_truncated) + ",";
    j += "\"exit_code\":" + jnum((long long)o.exit_code) + ",";
    j += "\"output\":" + jstr(memoc::util::bytesToUtf8(o.output)) + ",";
    j += "\"note\":" + jstr(o.timed_out
             ? "等待超时，已终止该进程及其子进程"
             : (o.exited ? "进程已结束" : "进程已启动（未等待）"));
    j += "}";
    r.output = j;
    // 结构化元信息（进「发给 LLM 的信封」；不进落库 output）。
    r.meta.emplace_back("pid", std::to_string((long long)o.pid));
    r.meta.emplace_back("exit_code", std::to_string((long long)o.exit_code));
    r.meta.emplace_back("exited", o.exited ? "true" : "false");
    r.meta.emplace_back("timed_out", o.timed_out ? "true" : "false");
    r.meta.emplace_back("output_truncated", o.out_truncated ? "true" : "false");
    r.ok = true;
    return r;
}

// proc_kill：终止 pid。只允许终止当前会话启动的进程（跨会话一律拒绝）。
// tree 默认 true —— 连同它启动的子进程一起杀（只杀本体会留下子进程继续跑）。
ToolResult runProcKill(const AgentContext& ctx, const json_mini::Value& args) {
    ToolResult r;
    const double pidv = argNum(args, "pid", 0);
    const bool tree = argBool(args, "tree", true);
    if (pidv <= 0) { r.error = "pid 无效"; r.ok = false; return r; }
    ::proc::Proc p;
    if (!::proc::FindByPid((long)pidv, &p)) {
        r.error = "未找到 pid=" + std::to_string((long long)pidv) + " 的子程序";
        r.ok = false;
        return r;
    }
    if (!ctx.session_id.empty() && p.tag != ctx.session_id) {
        r.error = "pid=" + std::to_string((long long)pidv) + " 不属于当前会话，禁止终止";
        r.ok = false;
        return r;
    }
    // 目标已经不在运行：诉求「它别再跑」已经达成，报"已退出"而不是"终止失败"。
    if (p.state != ::proc::PS_Running) {
        r.output = std::string("{\"pid\":") + std::to_string((long long)pidv) +
                   ",\"killed\":false,\"already_exited\":true,\"tree\":" +
                   (tree ? "true" : "false") + ",\"note\":\"进程已退出，无需终止\"}";
        r.ok = true;
        return r;
    }
    const bool killed = tree ? ::proc::TerminateTree((long)pidv) : ::proc::Terminate(p);
    auto slot = findSlot((unsigned long)pidv);
    if (slot) {
        std::lock_guard<std::mutex> lk(slot->mu);
        slot->done = true;
        slot->abnormal = true;
    }
    r.output = std::string("{\"pid\":") + std::to_string((long long)pidv) +
               ",\"killed\":" + (killed ? "true" : "false") +
               ",\"tree\":" + (tree ? "true" : "false") + "}";
    r.ok = killed;
    if (!killed) r.error = "终止失败";
    return r;
}

// 轮询等 slot 结束（timeout_ms<=0 时不等待）。
void waitSlotDone(const std::shared_ptr<Slot>& slot, double timeout_ms) {
    if (!slot || timeout_ms <= 0) return;
    const auto deadline = std::chrono::steady_clock::now() +
                         std::chrono::milliseconds((long long)timeout_ms);
    for (;;) {
        bool done = false;
        { std::lock_guard<std::mutex> lk(slot->mu); done = slot->done; }
        if (done) break;
        if (std::chrono::steady_clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// 已知进程 → 追加状态字段（state/running/exit_code/proc_id/exe_path/cwd/start_time）。
void appendKnownProcJson(std::string& j, const ::proc::Proc& p) {
    const ProcInfo info = toInfo(p);
    j += ",\"state\":" + jstr(info.state);
    j += ",\"running\":" + jbool(info.running);
    j += ",\"exit_code\":" + jnum(info.exit_code);
    j += ",\"proc_id\":" + jstr(info.proc_id);
    j += ",\"exe_path\":" + jstr(info.exe_path);
    j += ",\"cwd\":" + jstr(info.cwd);
    j += ",\"start_time\":" + jstr(info.start_time);
}

// proc_status：查 pid 的状态与已产生的输出。timeout_ms>0 时先等它退出。
ToolResult runProcStatus(const AgentContext& ctx, const json_mini::Value& args) {
    ToolResult r;
    const double pidv = argNum(args, "pid", 0);
    const double tmo  = argNum(args, "timeout_ms", 0);
    if (pidv <= 0) { r.error = "pid 无效"; r.ok = false; return r; }
    auto slot = findSlot((unsigned long)pidv);
    waitSlotDone(slot, tmo);
    ::proc::Proc p;
    const bool known = ::proc::FindByPid((long)pidv, &p);
    std::string j = "{\"pid\":" + std::to_string((long long)pidv);
    j += ",\"known\":" + std::string(known ? "true" : "false");
    if (known) appendKnownProcJson(j, p);
    std::string out;
    std::string label;
    std::string log_path;
    bool truncated = false;
    if (slot) {
        std::lock_guard<std::mutex> lk(slot->mu);
        out = slot->out;
        label = slot->label;
        log_path = slot->log_path;
        truncated = slot->out_truncated;
    }
    j += ",\"label\":" + jstr(label);
    j += ",\"log_file\":" + jstr(log_path);
    j += ",\"output_truncated\":" + jbool(truncated);
    j += ",\"output\":" + jstr(memoc::util::bytesToUtf8(out));
    j += "}";
    r.output = j;
    r.ok = true;
    return r;
}

// proc_list：列出当前会话正在运行的子程序。
ToolResult runProcList(const AgentContext& ctx, const json_mini::Value& args) {
    ToolResult r;
    const std::vector<ProcInfo> list = collectRunning(ctx.session_id);
    std::string j = "{\"count\":" + std::to_string(list.size()) + ",\"processes\":[";
    for (size_t i = 0; i < list.size(); ++i) {
        if (i) j += ",";
        const ProcInfo& it = list[i];
        j += "{\"pid\":" + jnum(it.pid);
        j += ",\"proc_id\":" + jstr(it.proc_id);
        j += ",\"start_time\":" + jstr(it.start_time);
        j += ",\"exe_path\":" + jstr(it.exe_path);
        j += ",\"cwd\":" + jstr(it.cwd);
        j += ",\"info\":" + jstr(it.label);
        j += "}";
    }
    j += "]}";
    r.output = j;
    r.ok = true;
    return r;
}

// ---- 工具执行：按名派发 ----
ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    json_mini::Value args;
    try { args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json); }
    catch (...) { args = json_mini::Value::makeObject(); }
    if (tc.name == "proc_run")   return runProcRun(ctx, args);
    if (tc.name == "proc_kill")  return runProcKill(ctx, args);
    if (tc.name == "proc_status") return runProcStatus(ctx, args);
    if (tc.name == "proc_list")  return runProcList(ctx, args);
    ToolResult r;
    r.error = "unknown proc tool: " + tc.name;
    r.ok = false;
    return r;
}

// ---- builtin shell 的底层实现 ----
// timeout_ms：等待上限（<=0 = 无限等）。超时会终止该命令及其子进程。
ToolResult runShell(const AgentContext& ctx, const std::string& cmd, long long timeout_ms) {
    ToolResult r;
    if (cmd.empty()) { r.error = "cmd empty"; r.ok = false; return r; }
#ifdef _WIN32
    const std::string exe = "cmd.exe";
    const std::string args = "/d /c \"" + cmd + "\"";
#else
    const std::string exe = "/bin/sh";
    const std::string args = "-c \"" + cmd + "\"";
#endif
    StartOutcome o = startProcess(ctx, exe, args, ctx.project_dir, true, timeout_ms, cmd, "");
    if (!o.ok) { r.error = o.error; r.ok = false; return r; }
    r.output = memoc::util::bytesToUtf8(o.output);
    if (o.out_truncated) r.output += "\n[输出超上限，已只保留最新一段；完整日志可用 log_file 落盘]";
    // 结构化元信息（进「发给 LLM 的信封」；不进落库 output）。
    // 🔴 以前 shell 成功时**不给退出码** ⇒ 模型无从判断"命令到底跑没跑成"。
    r.meta.emplace_back("exit_code", std::to_string((long long)o.exit_code));
    r.meta.emplace_back("output_truncated", o.out_truncated ? "true" : "false");
    if (o.timed_out) {
        r.meta.emplace_back("timed_out", "true");
        r.ok = false;
        r.error = "命令超时(" + std::to_string(timeout_ms) + "ms)，已终止该进程及其子进程(pid=" +
                  std::to_string((long long)o.pid) + ")";
        return r;
    }
    // 退出码语义（区分「命令不存在」/「没匹配到」/「真失败」）：
    //   0                       → 成功
    //   1 + 白名单命令           → 没匹配到，**不是失败**（findstr/grep/dir 找不到就返回 1）
    //   9009(cmd) / 127(sh)     → 命令不存在（明确告诉模型换等价命令，别再重复试）
    //   其它非 0                → 真失败
    const bool no_result = isNoResultExit(cmd, o.exit_code, r.output,
                                          ctx.shell_no_result_commands);
    r.ok = o.exited && (o.exit_code == 0 || no_result);
    if (r.ok && no_result) {
        r.output += "\n[命令执行完成，但没有匹配到任何结果(exit=" +
                    std::to_string(o.exit_code) + ")]";
    } else if (!r.ok) {
        if (o.exit_code == kCommandNotFoundExitCodePosix ||
            looksLikeCommandNotFound(r.output)) {
            r.error = "命令不存在(exit=" + std::to_string(o.exit_code) +
                      ")：当前系统没有这个命令，换用本系统存在的等价命令";
        } else {
            r.error = "exit=" + std::to_string(o.exit_code);
        }
    }
    return r;
}
// ---- 供 prompt 渲染用：当前会话仍在运行的子程序 ----
std::vector<ProcInfo> collectRunning(const std::string& tag) {
    std::vector<ProcInfo> out;
    const std::vector<::proc::Proc> procs = ::proc::ListRunningByTag(tag);
    for (const auto& p : procs) {
        ProcInfo info = toInfo(p);
        auto slot = findSlot((unsigned long)p.pid);
        if (slot) {
            std::lock_guard<std::mutex> lk(slot->mu);
            info.label = slot->label;
        }
        if (info.label.empty()) info.label = info.exe_path;
        out.push_back(info);
    }
    return out;
}

}  // namespace agent::infra::builtin::proc
