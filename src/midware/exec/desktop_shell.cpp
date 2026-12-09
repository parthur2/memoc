// midware/desktop_shell.cpp —— 桌面外壳接缝实现（窗口标题 sink + 启动任务）
#include "desktop_shell.h"

#include "../_util/midware.h"        // Log / WriteErrorLog
#include "../config/session_store.h"  // sweepNow（唯一 storage 依赖点在 session_store.cpp）
#include "../config/ui_config.h"      // UiConfig（retention 段）
#include "../utils/support/thread_guard.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>

namespace midware {

namespace {
std::mutex g_title_mu;
std::function<void(const std::string&)> g_title_sink;

// 窗体控制 sink（D50 / D58）：min / max / close = void()，
//   start_drag = void(int x, int y)（按下点屏幕坐标）。线程安全由锁保证。
//   这里的 callback 设计与 SetWindowTitleSink 同款 —— 锁拷贝再执行。
std::mutex g_win_mu;
std::function<void()> g_min_sink;
std::function<void()> g_max_sink;
std::function<void()> g_close_sink;
std::function<void(int, int)> g_start_drag_sink;
// 隐藏到托盘 sink：标题栏「隐藏到托盘」按钮 ⇒ 主窗隐藏 + 通知区留图标（进程继续跑）。
std::function<void()> g_hide_tray_sink;
// 窗口圆角 sink：写入 ui.window_corner 后通知窗口层立刻重设 DWM 圆角。
std::function<void(const std::string&)> g_corner_sink;
}  // namespace

void SetWindowTitleSink(std::function<void(const std::string& utf8_project_name)> f) {
    std::lock_guard<std::mutex> lk(g_title_mu);
    g_title_sink = std::move(f);
}

void NotifyWindowProjectTitle(const std::string& utf8_project_name) {
    std::function<void(const std::string&)> f;
    {
        std::lock_guard<std::mutex> lk(g_title_mu);
        f = g_title_sink;
    }
    if (f) f(utf8_project_name);
}

// SetWindowControlSinks —— 注册 4 个回调。一次性全部注册（窗口启动时调一次）；
//   后续单独重新注册某一个留作接口但当前不暴露（窗口层只需在 Open() 里注册一次即可）。
void SetWindowControlSinks(
    std::function<void()> on_minimize,
    std::function<void()> on_maximize_or_restore,
    std::function<void()> on_close,
    std::function<void(int x, int y)> on_start_drag) {
    std::lock_guard<std::mutex> lk(g_win_mu);
    g_min_sink  = std::move(on_minimize);
    g_max_sink  = std::move(on_maximize_or_restore);
    g_close_sink = std::move(on_close);
    g_start_drag_sink = std::move(on_start_drag);
}

// 取 sink 的小 helper —— 拷贝并清零局部变量再解锁，避免持锁执行外部代码。
// （保留为模板，给 handle*/Notify* 内部复用）
template <typename T>
static std::function<T> take_sink(std::function<T>& slot, std::mutex& mu) {
    std::lock_guard<std::mutex> lk(mu);
    auto f = std::move(slot);
    return f;
}

bool NotifyWindowMinimize()           { std::function<void()> f; { std::lock_guard<std::mutex> lk(g_win_mu); f = g_min_sink;  } return f && (f(), true); }
bool NotifyWindowMaximizeOrRestore()  { std::function<void()> f; { std::lock_guard<std::mutex> lk(g_win_mu); f = g_max_sink;  } return f && (f(), true); }
bool NotifyWindowClose()              { std::function<void()> f; { std::lock_guard<std::mutex> lk(g_win_mu); f = g_close_sink;} return f && (f(), true); }
bool NotifyWindowStartDrag(int x, int y) { std::function<void(int,int)> f; { std::lock_guard<std::mutex> lk(g_win_mu); f = g_start_drag_sink; } return f && (f(x, y), true); }

// 隐藏到托盘：单独一条 sink（不塞进上面的四合一 ⇒ 既有签名一个都不动）。
void SetWindowHideToTraySink(std::function<void()> f) {
    std::lock_guard<std::mutex> lk(g_win_mu);
    g_hide_tray_sink = std::move(f);
}

bool NotifyWindowHideToTray() {
    std::function<void()> f;
    {
        std::lock_guard<std::mutex> lk(g_win_mu);
        f = g_hide_tray_sink;
    }
    return f && (f(), true);
}

// 窗口圆角：注册一次（窗口层 Open 时），之后每次 ui.window_corner 变更都走这里热应用。
void SetWindowCornerSink(std::function<void(const std::string& utf8_mode)> f) {
    std::lock_guard<std::mutex> lk(g_win_mu);
    g_corner_sink = std::move(f);
}

void NotifyWindowCorner(const std::string& utf8_mode) {
    std::function<void(const std::string&)> f;
    {
        std::lock_guard<std::mutex> lk(g_win_mu);
        f = g_corner_sink;
    }
    if (f) f(utf8_mode);
}

bool StartDesktopStartupTasks() {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return false;

    std::thread([] {
        // 🔴 线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
        memoc::util::thread_guard::Context gctx;
        gctx.module = "retention_sweep";
        memoc::util::thread_guard::run(gctx, []() {
            std::this_thread::sleep_for(std::chrono::seconds(5));
            UiConfig cfg = UiConfig::loadOrDefault();
            std::string err;
            session_store::SweepResult r = session_store::sweepNow(
                cfg.retention_log_days, cfg.retention_session_days, cfg.retention_orphan_log_days, &err);
            if (!err.empty()) {
                WriteErrorLog("retention sweep(桌面端启动) 失败: %s", err.c_str());
                return;
            }
            Log("[midware] retention sweep(桌面端启动) log_rows=%lld sessions=%d log_dirs=%d vacuum=%d",
                r.log_rows_deleted, r.sessions_deleted, r.log_dirs_trashed, (int)r.vacuumed);
        }, [](const std::string& module, const std::string& what) {
            WriteErrorLog("[%s] 启动清扫线程异常已兜住（进程未崩）: %s",
                          module.c_str(), what.c_str());
        });
    }).detach();
    return true;
}

} // namespace midware
