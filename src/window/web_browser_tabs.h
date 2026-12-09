// web_browser_tabs.h —— 内置浏览器的 tab 表（窗口层的子层）：条目 + 创建队列 + 生命周期状态机。
// 🔴 关一个「还在异步创建」的 tab 时不能直接删条目：CEF 照样会把它创建出来 ⇒ 没主人的 browser
//    会变成孤儿（原生窗口残留 + 渲染进程常驻 ⇒ 内存不落）⇒ 用状态机把「关」推迟到真正销毁那一刻。
#pragma once

#include "include/cef_browser.h"

#include <map>
#include <string>
#include <vector>

namespace webviewwin {

// tab 的生命周期状态。
enum class WebTabState {
    kCreating,   // browser 还在异步创建（还没挂上）
    kReady,      // browser 就绪（原生窗口可显示/隐藏）
    kClosing,    // 用户已关 ⇒ 等 browser 真正销毁后再删条目
};

// 一个网址 tab = 一个原生 browser + 它的导航状态。
struct WebTab {
    int id = 0;
    WebTabState state = WebTabState::kCreating;
    int gen = 0;                 // 同一 id 的第几代 browser（id 被复用时区分新旧）
    int browser_id = 0;          // CEF browser identifier（0 = 还没挂上）
    CefRefPtr<CefBrowser> browser;
    std::string url;
    std::string title;
    std::string pending_url;     // browser 创建前排队的地址（创建完再加载）
    bool loading = false;
    bool can_back = false;
    bool can_forward = false;
    bool from_link = false;      // 由网页里的外链开的（判据：外链策略 / 上限）
    int applied[4] = {-1, -1, -1, -1};   // 已落位矩形（-1 = 未落位 ⇒ 必须重新落位）
};

// 等待与 CEF 的 OnAfterCreated 配对的创建请求（FIFO：browser 按创建顺序回调）。
struct WebTabPending {
    int tab_id = 0;
    int gen = 0;
};

// 刚创建出来的 browser 该不该接住？
// 🔴 「不该接住」的三种情形都必须让调用方**立刻 CloseBrowser** —— 否则它成了没人管的孤儿
//    （CEF 照样持有它 ⇒ 渲染进程常驻 ⇒ 内存只涨不落），而它在界面上完全看不出来。
enum class WebTabAdopt {
    kAdopt,          // 接住（tab 还在、也不是上一代）
    kDestroyOrphan,  // 主人已经没了（tab 被删了）⇒ 必须销毁
    kDestroyStale,   // 同一 id 的上一代（前端把 id 复用了）⇒ 必须销毁
    kDestroyClosed,  // 主人已被关掉（Closing）⇒ 必须销毁
};

// tab 表：条目 + 创建队列（窗口层只管「CEF 回调怎么落到 tab 上」，不直接碰容器）。
class WebTabTable {
public:
    WebTab* find(int tab_id);
    WebTab* findByBrowser(int browser_id);

    // 新建条目（Creating，gen = 1）。
    WebTab* create(int tab_id);
    // 复用一条「正在关闭」的条目（前端把刚关掉的 id 又用回来时）⇒ gen++ ⇒ 旧 browser 的回调认得出上一代。
    WebTab* reviveClosing(int tab_id);
    // 关一个还在创建的 tab ⇒ 条目留着、只置 Closing（browser 还没挂上 ⇒ 无从销毁）。
    bool markClosing(int tab_id);
    void erase(int tab_id);

    // 这个刚创建出来的 browser 该不该接住（判定逻辑单独抽出来 ⇒ 可被单元测试覆盖）。
    WebTabAdopt decide(int tab_id, int gen) const;
    // 接住这个 browser（把 tab 标成 Ready 并记住 browser identifier）。
    bool adopt(int tab_id, int gen, int browser_id);
    // 这个 browser 已经销毁了（主人已关 ⇒ 顺手把条目收掉）。
    void finishClosed(int tab_id, int gen);

    void pushPending(int tab_id, int gen);
    bool popPending(WebTabPending* out);
    void dropPendingLast(int tab_id);

    size_t liveCount() const;
    int firstLiveId() const;
    bool hasLinkTab() const;

    template <typename F>
    void forEach(F fn) {
        for (auto& kv : tabs_) fn(kv.second);
    }

    template <typename F>
    void forEach(F fn) const {
        for (const auto& kv : tabs_) fn(kv.second);
    }

private:
    std::map<int, WebTab> tabs_;
    std::vector<WebTabPending> pending_;
};

}  // namespace webviewwin
