// utils/support/thread_guard.h —— 后台线程体统一防崩护栏（2026-11-01 崩溃根因的公共收口）。
// 线程体里逃出去的异常 ⇒ std::terminate ⇒ abort() ⇒ **整个 memoc 进程崩**（不是单次任务失败）。
// 11-01 02:53 的崩溃即此因：调用栈 = Session::runTask → Core::runTask → terminate → abort。
#pragma once

#include <functional>
#include <string>

namespace memoc::util::thread_guard {

// 线程体被调用时的上下文（用于日志与落库定位）。
struct Context {
    std::string module;      // 线程所属模块名（如 "chat_run" / "session_status_watch"）
    std::string conversation; // 会话 id（可空；用于 warn 日志按会话路由）
    std::string detail;      // 补充说明（可空）
};

// 异常兜底回调：线程体抛异常时调用，用于把错误落库（errordata / oplogs 等）。
// 参数：module = 线程模块名；what = 异常描述（已含 "exception: " 前缀或 "unknown exception"）。
using CrashHandler = std::function<void(const std::string& module, const std::string& what)>;

// 记一条 warn 日志并调用兜底回调（回调自己抛异常也会被二次兜住，不带崩进程）。
void reportCrash(const Context& ctx, const std::string& what, const CrashHandler& on_crash);

// 执行线程体并兜住所有异常（std::exception 与未知异常都接）。
// 参数：ctx = 线程上下文；body = 线程体；on_crash = 异常兜底回调（可空）。
// 返回：线程体是否正常跑完（false = 抛过异常，已被兜住）。
bool run(const Context& ctx, const std::function<void()>& body, const CrashHandler& on_crash);

}  // namespace memoc::util::thread_guard
