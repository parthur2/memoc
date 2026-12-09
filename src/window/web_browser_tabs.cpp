// web_browser_tabs.cpp —— 内置浏览器 tab 表的实现：条目查找 / 创建队列 / 生命周期状态迁移。
#include "web_browser_tabs.h"

namespace webviewwin {

WebTab* WebTabTable::find(int tab_id) {
    auto it = tabs_.find(tab_id);
    return (it == tabs_.end()) ? nullptr : &it->second;
}

// 按 CEF 的 browser identifier 精确找 tab（不再经 tab_id 二次反查 ⇒ 少一个可能失配的容器）。
WebTab* WebTabTable::findByBrowser(int browser_id) {
    if (browser_id <= 0) return nullptr;
    for (auto& kv : tabs_) {
        if (kv.second.browser_id == browser_id) return &kv.second;
    }
    return nullptr;
}

// 新建条目（Creating，gen = 1）。
WebTab* WebTabTable::create(int tab_id) {
    WebTab t;
    t.id = tab_id;
    t.state = WebTabState::kCreating;
    t.gen = 1;
    auto res = tabs_.emplace(tab_id, t);
    return &res.first->second;
}

// 复用一条「正在关闭」的条目（前端把刚关掉的 id 又用回来时）⇒ gen++ ⇒ 旧 browser 的回调认得出上一代。
WebTab* WebTabTable::reviveClosing(int tab_id) {
    WebTab* t = find(tab_id);
    if (!t || t->state != WebTabState::kClosing) return nullptr;
    t->state = WebTabState::kCreating;
    t->gen += 1;
    t->browser = nullptr;
    t->browser_id = 0;
    t->url.clear();
    t->title.clear();
    t->pending_url.clear();
    t->loading = false;
    t->can_back = false;
    t->can_forward = false;
    t->applied[0] = t->applied[1] = t->applied[2] = t->applied[3] = -1;
    return t;
}

// 关一个还在创建的 tab ⇒ 条目留着、只置 Closing（browser 还没挂上 ⇒ 无从销毁）。
bool WebTabTable::markClosing(int tab_id) {
    WebTab* t = find(tab_id);
    if (!t) return false;
    t->state = WebTabState::kClosing;
    return true;
}

void WebTabTable::erase(int tab_id) {
    tabs_.erase(tab_id);
}

// 这个刚创建出来的 browser 该不该接住（判定逻辑单独抽出来 ⇒ 可被单元测试覆盖）。
WebTabAdopt WebTabTable::decide(int tab_id, int gen) const {
    auto it = tabs_.find(tab_id);
    if (it == tabs_.end()) return WebTabAdopt::kDestroyOrphan;
    const WebTab& t = it->second;
    if (t.gen != gen) return WebTabAdopt::kDestroyStale;
    if (t.state == WebTabState::kClosing) return WebTabAdopt::kDestroyClosed;
    return WebTabAdopt::kAdopt;
}

// 接住这个 browser（把 tab 标成 Ready 并记住 browser identifier）。
bool WebTabTable::adopt(int tab_id, int gen, int browser_id) {
    WebTab* t = find(tab_id);
    if (!t || t->gen != gen) return false;
    t->browser_id = browser_id;
    t->state = WebTabState::kReady;
    return true;
}

// 这个 browser 已经销毁了（主人已关 ⇒ 顺手把条目收掉）。
void WebTabTable::finishClosed(int tab_id, int gen) {
    WebTab* t = find(tab_id);
    if (!t || t->gen != gen) return;
    if (t->state == WebTabState::kClosing) tabs_.erase(tab_id);
}

void WebTabTable::pushPending(int tab_id, int gen) {
    WebTabPending p;
    p.tab_id = tab_id;
    p.gen = gen;
    pending_.push_back(p);
}

// 取出下一个待配对的创建请求（队列空 ⇒ 返回 false）。
bool WebTabTable::popPending(WebTabPending* out) {
    if (pending_.empty() || !out) return false;
    *out = pending_.front();
    pending_.erase(pending_.begin());
    return true;
}

// 摘掉最后一条创建请求（CreateBrowser 失败时用 ⇒ 别让队列错位）。
void WebTabTable::dropPendingLast(int tab_id) {
    for (size_t i = pending_.size(); i > 0; --i) {
        if (pending_[i - 1].tab_id == tab_id) {
            pending_.erase(pending_.begin() + (i - 1));
            return;
        }
    }
}

// 活着的 tab 数（不含 Closing ⇒ 页签上限按它算）。
size_t WebTabTable::liveCount() const {
    size_t n = 0;
    for (const auto& kv : tabs_) {
        if (kv.second.state != WebTabState::kClosing) n++;
    }
    return n;
}

// 第一颗活着的 tab（没有就 0 ⇒ 都不激活）。
int WebTabTable::firstLiveId() const {
    for (const auto& kv : tabs_) {
        if (kv.second.state != WebTabState::kClosing) return kv.first;
    }
    return 0;
}

// 有没有「由外链开的」tab（判据：外链策略 ⇒ 第 2 个外链在当前页打开）。
bool WebTabTable::hasLinkTab() const {
    for (const auto& kv : tabs_) {
        if (kv.second.from_link && kv.second.state != WebTabState::kClosing) return true;
    }
    return false;
}

}  // namespace webviewwin
