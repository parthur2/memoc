// utils/support/thread_guard.cpp —— 后台线程体统一防崩护栏的实现。
// 口径：异常一律不逃出线程 ⇒ std::terminate 不会发生 ⇒ 整个进程不会被 abort 掉。
#include "thread_guard.h"

#include "warn_log.h"

#include <exception>

namespace memoc::util::thread_guard {

namespace {

// 异常描述拼成一行（供日志与落库共用）。
std::string describe(const char* kind, const char* what) {
    std::string s = kind;
    if (what && *what) {
        s += ": ";
        s += what;
    }
    return s;
}

}  // namespace

// 记一条 warn 日志 + 调兜底回调（回调自己抛异常也不能带崩进程 ⇒ 二次兜住）。
void reportCrash(const Context& ctx, const std::string& what, const CrashHandler& on_crash) {
    std::string msg = "线程异常已兜住（进程未崩）: module=" + ctx.module;
    if (!ctx.conversation.empty()) msg += " sid=" + ctx.conversation;
    if (!ctx.detail.empty()) msg += " [" + ctx.detail + "]";
    msg += " : " + what;
    logWarn(ctx.conversation, msg);
    if (!on_crash) return;
    try {
        on_crash(ctx.module, what);
    } catch (...) {
        // 兜底回调自己失败也不能让进程崩 ⇒ 只记日志。
        logWarn(ctx.conversation, "线程异常兜底回调再失败（已忽略）: module=" + ctx.module + " : " + what);
    }
}

bool run(const Context& ctx, const std::function<void()>& body, const CrashHandler& on_crash) {
    if (!body) return true;
    try {
        body();
        return true;
    } catch (const std::exception& e) {
        reportCrash(ctx, describe("exception", e.what()), on_crash);
        return false;
    } catch (...) {
        reportCrash(ctx, "unknown exception", on_crash);
        return false;
    }
}

}  // namespace memoc::util::thread_guard
