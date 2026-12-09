// web_browser_host.h —— 内置浏览器：**每个网址 tab 一个原生 CEF browser** 的宿主（独立 client，不碰主窗 g_client）。
// 🔴 网页里的链接一律留在程序内：弹窗 / 另开标签都在内置浏览器里新开 tab，不外泄给系统浏览器。
#pragma once

#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_frame.h"
#include "web_browser_tabs.h"

#include <string>

namespace webviewwin {

// 主窗句柄：内置浏览器的原生窗口挂在它下面（定义在 webview_window.cpp）。
CefWindowHandle MainWindowHandle();

// 主 CEF browser 的句柄：内置浏览器要排在它**之上**（定义在 webview_window.cpp）。
CefWindowHandle MainBrowserHandle();

// 主 CEF browser 的主 frame：内置浏览器的事件要送回**主页面**的 JS。
CefRefPtr<CefFrame> MainBrowserFrame();

// 内置浏览器宿主（进程级单例）：多网址 tab + 落位矩形 + 导航状态 + 事件出口。
class WebBrowserHost {
public:
    static WebBrowserHost& instance();

    // 打开网址：tab_id > 0 ⇒ 在该 tab 里加载并激活；tab_id <= 0 ⇒ 新建一个 tab。
    // 返回实际使用的 tab id（0 = 失败）。
    int open(int tab_id, const std::string& url, int x, int y, int w, int h, std::string* err);

    // 激活已存在的 tab（显示它、隐藏其它原生窗口）。
    bool switchTab(int tab_id, std::string* err);

    // 关闭 tab（销毁它的原生 browser）。
    // next_active：关完后该激活哪个 tab（前端算好，**正负号都认**；0 = 都不激活）。
    bool closeTab(int tab_id, int next_active);

    // 在指定 tab 里加载地址（tab_id = 0 ⇒ 激活的 tab）。
    bool load(int tab_id, const std::string& url, std::string* err);

    // 导航：action = back / forward / reload（tab_id = 0 ⇒ 激活的 tab）。
    bool nav(int tab_id, const std::string& action, std::string* err);

    // 更新落位矩形（前端轮询上报）：套到所有 tab 的原生窗口，并显示激活的那个。
    void setRect(int x, int y, int w, int h);

    // 隐藏全部原生窗口（页签切走 / 辅助区关闭时必须调，否则窗口变孤儿浮在应用上）。
    void hide();

    // 全量状态 JSON：{ ok, active, tabs:[{id,url,title,loading,canBack,canForward}] }。
    std::string stateJson() const;

    // 事件出口：内置浏览器的事件（地址变化等）要送回**主页面**的 JS（主 frame 由窗口层提供）。
    void pushEvent(const std::string& json);

    // ---- 供 WebBrowserClient 回调（CEF 生命周期） ----
    void onBrowserCreated(CefRefPtr<CefBrowser> browser);
    void onBrowserClosed(int browser_id);
    void onLoadingState(int browser_id, bool loading, bool can_back, bool can_forward);
    void onAddressChanged(int browser_id, const std::string& url);
    void onTitleChanged(int browser_id, const std::string& title);

    // 网页里的「另开一个」请求（弹窗 / 中键 / Ctrl+点击）：在内置浏览器里开这个网址。
    // 🔴 口径（用户 2026-11-01）：**第 1 个外链新开 tab，第 2 个起在当前页面打开** ⇒ tab 不会越点越多。
    // 返回 true = 已接管（调用方要取消 CEF 的默认行为，否则地址会落到系统浏览器）。
    bool onNewTabRequest(const std::string& url, const std::string& base_url);

private:
    // 网址 tab 的上限（用户 2026-11-01）：页签条最多排两行 ⇒ 再多就挤没了。
    static constexpr int kMaxTabs = 10;

    WebBrowserHost() = default;

    WebTab* activeTab();
    int createTab(int tab_id, const std::string& url, bool from_link, std::string* err);
    void applyRect(WebTab& t);
    void showOnly(int tab_id);
    void emitNavEvent(const WebTab& t);
    void invalidateRect(WebTab& t);
    void pushTabsEvent();
    std::string tabsJson() const;

    WebTabTable tabs_;
    int active_ = 0;
    int next_id_ = -1;                    // 本类兜底分配的 tab id（负数 ⇒ 不与前端的正数 id 撞）
    int rect_[4] = {0, 0, 0, 0};
    bool has_rect_ = false;
    CefRefPtr<CefClient> client_;
};

// 把内置浏览器的命令实现注册到 midware 接缝（窗口层启动时调一次）。
void RegisterWebBrowserSink();

}  // namespace webviewwin
