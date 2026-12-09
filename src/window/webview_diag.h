// webview_diag.h —— 渲染进程可观测性：console 落盘 / 渲染进程崩溃回调 / 内存水位看门狗。
// 用途：渲染进程被系统 OOM 打死时，此前零线索（CEF 原生回调 + 进程视角水位）。
#pragma once

#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_display_handler.h"
#include "include/cef_request_handler.h"

#include <cstddef>
#include <functional>
#include <map>
#include <string>

namespace webviewwin {

// 渲染进程内存告警线（MB）：超过即落一条告警（被打死前的最后线索）。
constexpr std::size_t kRendererRssWarnMb = 1024;
// 渲染进程内存「请前端降级」线（MB）：超过就把事件推给页面 ⇒ 页面主动收起展开内容。
// 🔴 为什么要有：渲染进程被系统 OOM 打死 ⇒ 页面直接崩（CEF 154 不自动恢复）。
//   只在 C++ 侧记日志救不了 ⇒ 得让页面**主动降级**，尽量别走到 OOM 那一步。
constexpr std::size_t kRendererRssDegradeMb = 1536;

// —— 崩溃自动恢复的熔断口径 ——
// 🔴 为什么必须熔断：CEF 154（Alloy 风格）不会自动重建渲染进程，崩溃后页面就是死的；
//    但「自动 reload」会变成崩溃循环（reload → 又把长会话整量渲染 → 又 OOM → 又崩）。
//    ⇒ 窗口内崩溃次数达到上限就停止自动恢复，把决定权交回用户（手动 F5）。
constexpr int kAutoReloadMaxCrashes = 3;         // 窗口内第 3 次崩溃即熔断
constexpr long long kAutoReloadWindowMs = 60000;  // 熔断窗口 60 秒
constexpr long long kAutoReloadDelayMs = 500;     // 崩溃后延迟多久重载（等 CEF 清理完）

// console 落盘：JS 的 error/warning 此前完全不可见 ⇒ 白屏后无从查起。
class DiagDisplayHandler : public CefDisplayHandler {
public:
    bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level,
                          const CefString& message, const CefString& source, int line) override;
    IMPLEMENT_REFCOUNTING(DiagDisplayHandler);
};

// 崩溃 dump 的落盘目录（空串 = 取不到）。
//   CEF 没有外部 handler 时会把**主程序自己**重新拉起当 crashpad-handler
//   （见 cef_crash_util.h 的 ExternalHandler 说明）⇒ 发行包里没有独立的
//   crashpad_handler.exe 也照样出 dump，落在 %LOCALAPPDATA%\[AppName]\User Data\Crashpad\reports。
std::string CrashpadReportsDir();

// 渲染进程生命周期回调（CEF 原生）：崩溃 / 假死 / 恢复都落盘 ⇒ 时刻与原因都准。
class RenderProcessHandler : public CefRequestHandler {
public:
    bool OnRenderProcessUnresponsive(CefRefPtr<CefBrowser> browser,
                                     CefRefPtr<CefUnresponsiveProcessCallback> callback) override;
    void OnRenderProcessResponsive(CefRefPtr<CefBrowser> browser) override;
    void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
                                   int error_code, const CefString& error_string) override;

    // 登记主窗 browser（只有主窗崩溃才自动恢复；DevTools 等 secondary browser 不管）。
    void setMainBrowserId(int id) { main_browser_id_ = id; }
    // 熔断时的通知钩子（让窗口层给用户一个看得见的提示；空表示不提示）。
    void setBlockedNotice(std::function<void(const std::string&)> fn) { onBlocked_ = std::move(fn); }
    // 窗口内已发生的崩溃次数（自证 / 闸门用）。
    int crashCount() const { return crash_count_; }
    IMPLEMENT_REFCOUNTING(RenderProcessHandler);

private:
    // 熔断判定：窗口内崩溃次数达到上限 ⇒ 不再自动重载。
    bool allowAutoReload(long long now);

    int main_browser_id_ = 0;                       // 主窗 browser 的 identifier
    long long last_crash_ms_ = 0;                   // 上一次崩溃的时刻
    int crash_count_ = 0;                           // 窗口内崩溃次数
    std::function<void(const std::string&)> onBlocked_;
};

// 渲染进程看门狗：盯渲染子进程的工作集水位与存活（崩溃前的领先指标）。
class RendererWatchdog {
public:
    // 周期性调用（消息泵里调）；内部按时间节流，2 秒才真正巡一次。
    void tick();
    // 单例（看门狗要跨调用记住每个渲染进程的状态）。
    static RendererWatchdog& instance();
    // 高水位通知钩子：high=true ⇒ 已越过降级线（页面要主动收起内容）；false ⇒ 已回落。
    void setDegradeNotify(std::function<void(bool, std::size_t)> fn) { onDegrade_ = std::move(fn); }
    // 把当前水位状态再推一次（页面刚加载完时用 ⇒ 早期事件不会丢）。
    void pushDegradeState();
    // 是否处于高水位（自证 / 闸门用）。
    bool degraded() const { return degraded_; }
    // 本轮观测到的渲染进程峰值工作集（MB）。
    std::size_t peakRssMb() const { return peakRssMb_; }

private:
    struct Proc {
        std::size_t rssBytes = 0;    // 上次巡到的工作集字节
        long long bornMs = 0;        // 首次见到该进程的时刻
        long long lastRssLogMs = 0;  // 上次打内存水位的时刻
        bool warned = false;         // 是否已打过内存告警（只告警一次，避免刷屏）
    };

    // 认一个子进程是不是渲染进程（命令行只查一次；命中与否都缓存）。
    bool classify(unsigned int pid, bool logCmd);
    // 巡一个渲染进程：记水位（首见 / 逼近上限 / 常态），返回它当前的状态。
    Proc observe(unsigned int pid, long long now);
    // 报这一轮没出现的渲染进程（上一轮还在、这一轮不见了 ⇒ 它死了）。
    void reportGone(long long now, const std::map<long long, Proc>& alive);
    // 判定这一轮的水位是否越过降级线（带 20% 迟滞 ⇒ 不在阈值附近来回抖）。
    void checkDegrade(const std::map<long long, Proc>& alive);

    std::map<long long, Proc> seen_;      // 在跑的渲染进程
    std::map<long long, bool> kinds_;     // 子进程 pid → 是否渲染进程（命令行只查一次）
    long long lastTickMs_ = 0;
    bool firstTick_ = false;              // 首巡打一条「看门狗起来了」的自证
    bool degraded_ = false;               // 是否处于高水位（已通知页面降级）
    std::size_t peakRssMb_ = 0;          // 渲染进程峰值工作集（MB）
    std::function<void(bool, std::size_t)> onDegrade_;
};

}  // namespace webviewwin
