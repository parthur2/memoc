// test/scripts/thread_guard/test_thread_guard.cpp —— 线程防崩护栏的单测。
// 被测对象 = memoc::util::thread_guard（src/utils/support/thread_guard.{h,cpp}）。
// 核心断言：线程体抛异常时，异常**不逃出**线程 ⇒ 进程不崩（不会 std::terminate / abort）。
#include "utils/support/thread_guard.h"

#include "utils/support/warn_log.h"

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <thread>

namespace tg = memoc::util::thread_guard;

namespace {

int g_pass = 0;
int g_fail = 0;

void report(const char* name, bool passed, const char* fmt, ...) {
    char detail[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    if (passed) {
        ++g_pass;
        std::printf("[PASS] %s — %s\n", name, detail);
    } else {
        ++g_fail;
        std::printf("[FAIL] %s — %s\n", name, detail);
    }
}

// 派生自 std::exception 的自定义异常（验 std::exception 分支确实接到了具体 what）。
class MyError : public std::exception {
public:
    explicit MyError(std::string m) : msg_(std::move(m)) {}
    const char* what() const noexcept override { return msg_.c_str(); }
private:
    std::string msg_;
};

// T1 正常线程体 ⇒ 返回 true、无回调、无异常。
void testNormalBody() {
    std::atomic<bool> ran{false};
    std::atomic<bool> crashed{false};
    tg::Context ctx;
    ctx.module = "t1";
    const bool clean = tg::run(ctx, [&]() { ran.store(true); },
                               [&](const std::string&, const std::string&) { crashed.store(true); });
    report("T1 正常线程体不触发兜底", clean && ran.load() && !crashed.load(),
           "clean=%d ran=%d crashed=%d", (int)clean, (int)ran.load(), (int)crashed.load());
}

// T2 std::exception 异常 ⇒ 被兜住（run 返回 false）、回调被调用、进程活着。
void testStdException() {
    std::atomic<bool> crashed{false};
    std::string what_seen;
    std::string module_seen;
    tg::Context ctx;
    ctx.module = "t2";
    ctx.conversation = "sid-t2";
    ctx.detail = "detail-t2";
    const bool clean = tg::run(ctx, []() { throw MyError("boom-t2"); },
        [&](const std::string& m, const std::string& w) {
            crashed.store(true);
            module_seen = m;
            what_seen = w;
        });
    report("T2 std::exception 被兜住（进程未崩）", !clean && crashed.load(),
           "clean=%d crashed=%d what=%s", (int)clean, (int)crashed.load(), what_seen.c_str());
    report("T2 回调收到模块名与异常描述",
           module_seen == "t2" && what_seen.find("boom-t2") != std::string::npos,
           "module=%s what=%s", module_seen.c_str(), what_seen.c_str());
}

// T3 未知异常（非 std::exception）⇒ 也被兜住。
void testUnknownException() {
    std::atomic<bool> crashed{false};
    std::string what_seen;
    tg::Context ctx;
    ctx.module = "t3";
    const bool clean = tg::run(ctx, []() { throw 42; },
        [&](const std::string&, const std::string& w) { crashed.store(true); what_seen = w; });
    report("T3 未知异常被兜住（进程未崩）", !clean && crashed.load(),
           "clean=%d crashed=%d what=%s", (int)clean, (int)crashed.load(), what_seen.c_str());
    report("T3 未知异常描述为 unknown exception",
           what_seen.find("unknown exception") != std::string::npos, "what=%s", what_seen.c_str());
}

// T4 兜底回调自己抛异常 ⇒ 不许把进程带崩（回调被二次兜住）。
void testCallbackThrows() {
    tg::Context ctx;
    ctx.module = "t4";
    bool reached = false;
    const bool clean = tg::run(ctx, []() { throw std::runtime_error("boom-t4"); },
        [&](const std::string&, const std::string&) {
            reached = true;
            throw std::runtime_error("callback-boom");
        });
    report("T4 兜底回调再抛异常也不崩进程", !clean && reached,
           "clean=%d reached=%d（进程仍活着 ⇒ 这行能打印出来）", (int)clean, (int)reached);
}

// T5 空线程体 ⇒ 视为正常跑完（不崩、不回调）。
void testEmptyBody() {
    tg::Context ctx;
    ctx.module = "t5";
    std::atomic<bool> crashed{false};
    const bool clean = tg::run(ctx, nullptr,
        [&](const std::string&, const std::string&) { crashed.store(true); });
    report("T5 空线程体按正常处理", clean && !crashed.load(),
           "clean=%d crashed=%d", (int)clean, (int)crashed.load());
}

// T6 真线程里跑一个抛异常的线程体 ⇒ 线程结束后主线程仍能继续（等价于「进程没崩」）。
void testRealThread() {
    std::atomic<bool> finished{false};
    std::atomic<bool> crashed{false};
    std::thread th([&]() {
        tg::Context ctx;
        ctx.module = "t6";
        tg::run(ctx, []() { throw std::runtime_error("boom-t6"); },
            [&](const std::string&, const std::string&) { crashed.store(true); });
        finished.store(true);
    });
    th.join();
    report("T6 真实线程内异常被兜住且线程正常收尾", finished.load() && crashed.load(),
           "finished=%d crashed=%d", (int)finished.load(), (int)crashed.load());
}

}  // namespace

int main() {
    testNormalBody();
    testStdException();
    testUnknownException();
    testCallbackThrows();
    testEmptyBody();
    testRealThread();

    std::printf("===========\nTotal: %d/%d (%d%%)\n", g_pass, g_pass + g_fail,
                (g_pass + g_fail) ? (g_pass * 100 / (g_pass + g_fail)) : 0);
    return g_fail ? 1 : 0;
}
