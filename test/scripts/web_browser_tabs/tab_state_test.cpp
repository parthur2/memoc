// tab_state_test.cpp —— 内置浏览器 tab 生命周期状态机的单元测试（纯逻辑，不碰 CEF 运行时）。
// 🔴 守 P0-1/P0-2：关掉「还在创建」的 tab 不能提前删条目（CEF 照样会把它建出来 ⇒ 成了没人管的
//    孤儿 ⇒ 渲染进程常驻 ⇒ 内存不落）；同一个 id 被复用时上一代的回调不能盖到新 tab 上。
#include "../../../src/window/web_browser_tabs.h"

#include <cstdio>
#include <string>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& name, const std::string& detail) {
    if (cond) {
        g_pass++;
        std::printf("PASS  %s %s\n", name.c_str(), detail.c_str());
    } else {
        g_fail++;
        std::printf("FAIL  %s %s\n", name.c_str(), detail.c_str());
    }
}

void test_create() {
    webviewwin::WebTabTable t;
    webviewwin::WebTab* tab = t.create(7);
    check(tab != nullptr, "新建 tab ⇒ 有条目", "");
    check(tab && tab->state == webviewwin::WebTabState::kCreating, "新建 tab ⇒ Creating 态", "");
    check(tab && tab->gen == 1, "新建 tab ⇒ gen=1", "");
    check(t.liveCount() == 1, "新建 tab ⇒ 活着的计数 +1", "");
    check(t.find(7) == tab, "新建 tab ⇒ 能按 id 找到", "");
}

// 🔴 P0-1 的核心：关一个还在创建的 tab，**条目必须留着**（否则 CEF 回调找不到主人）。
void test_close_creating() {
    webviewwin::WebTabTable t;
    t.create(7);
    check(t.markClosing(7), "关一个 Creating 的 tab ⇒ 标记成功", "");
    check(t.find(7) != nullptr, "关一个 Creating 的 tab ⇒ 条目还在（不能提前删）", "");
    check(t.find(7) && t.find(7)->state == webviewwin::WebTabState::kClosing,
          "关一个 Creating 的 tab ⇒ 变成 Closing 态", "");
    check(t.liveCount() == 0, "Closing 的 tab 不计入活着的数量", "");
    check(!t.markClosing(999), "关一个不存在的 tab ⇒ 失败", "");
}

void test_decide() {
    webviewwin::WebTabTable t;
    t.create(7);
    check(t.decide(7, 1) == webviewwin::WebTabAdopt::kAdopt,
          "tab 在、gen 对 ⇒ 接住", "");
    check(t.decide(7, 2) == webviewwin::WebTabAdopt::kDestroyStale,
          "gen 对不上 ⇒ 认得出是上一代（必须销毁）", "");
    check(t.decide(999, 1) == webviewwin::WebTabAdopt::kDestroyOrphan,
          "tab 没了 ⇒ 认得出是孤儿（必须销毁）", "");
    t.markClosing(7);
    check(t.decide(7, 1) == webviewwin::WebTabAdopt::kDestroyClosed,
          "主人已关 ⇒ 认得出（必须销毁）", "");
}

// 🔴 P0-2 的核心：同一个 id 被复用 ⇒ 旧回调认得出上一代 ⇒ 新 tab 不被盖掉。
void test_reuse_same_id() {
    webviewwin::WebTabTable t;
    t.create(5);
    t.markClosing(5);
    webviewwin::WebTab* again = t.reviveClosing(5);
    check(again != nullptr, "id 被复用 ⇒ 复用同一条 Closing 的条目", "");
    check(again && again->gen == 2, "id 被复用 ⇒ gen 递增（区分新旧两代）", "");
    check(again && again->state == webviewwin::WebTabState::kCreating,
          "id 被复用 ⇒ 回到 Creating 态", "");
    check(t.decide(5, 1) == webviewwin::WebTabAdopt::kDestroyStale,
          "id 被复用 ⇒ 上一代的回调必须销毁", "");
    check(t.decide(5, 2) == webviewwin::WebTabAdopt::kAdopt,
          "id 被复用 ⇒ 新一代的回调正常接住", "");
    check(t.reviveClosing(5) == nullptr, "非 Closing 的条目不能被复用", "");
}

void test_pending_fifo() {
    webviewwin::WebTabTable t;
    t.pushPending(5, 1);
    t.pushPending(6, 1);
    webviewwin::WebTabPending p;
    check(t.popPending(&p) && p.tab_id == 5, "创建队列按 FIFO 配对（先 5）", "");
    check(t.popPending(&p) && p.tab_id == 6, "创建队列按 FIFO 配对（再 6）", "");
    check(!t.popPending(&p), "队列空了 ⇒ 没有可配对的", "");
    t.pushPending(7, 1);
    t.dropPendingLast(7);
    check(!t.popPending(&p), "摘掉最后一条创建请求后队列为空", "");
}

void test_browser_binding() {
    webviewwin::WebTabTable t;
    t.create(8);
    check(t.adopt(8, 1, 4321), "接住 browser ⇒ 成功", "");
    check(t.find(8) && t.find(8)->state == webviewwin::WebTabState::kReady,
          "接住 browser ⇒ 变成 Ready 态", "");
    check(t.findByBrowser(4321) == t.find(8), "按 browser identifier 精确找到 tab", "");
    check(t.findByBrowser(9999) == nullptr, "别的 browser identifier 找不到 tab", "");
    check(!t.adopt(8, 2, 4322), "gen 对不上 ⇒ 不许接住", "");
}

void test_finish_closed() {
    webviewwin::WebTabTable t;
    t.create(9);
    t.markClosing(9);
    t.finishClosed(9, 1);
    check(t.find(9) == nullptr, "Closing 的 tab 在 browser 销毁后收掉", "");
    webviewwin::WebTabTable t2;
    t2.create(10);
    t2.adopt(10, 1, 555);
    t2.finishClosed(10, 1);
    check(t2.find(10) != nullptr, "还活着的 tab 不会被误收", "");
}

void test_link_tab_and_order() {
    webviewwin::WebTabTable t;
    t.create(1);
    webviewwin::WebTab* link = t.create(2);
    if (link) link->from_link = true;
    check(t.hasLinkTab(), "有外链开的 tab", "");
    t.markClosing(2);
    check(!t.hasLinkTab(), "Closing 的外链 tab 不算（外链策略按活着的算）", "");
    check(t.firstLiveId() == 1, "第一颗活着的 tab", "");
    t.markClosing(1);
    check(t.firstLiveId() == 0, "没有活着的 tab ⇒ 0（都不激活）", "");
}

} // namespace

int main() {
    test_create();
    test_close_creating();
    test_decide();
    test_reuse_same_id();
    test_pending_fifo();
    test_browser_binding();
    test_finish_closed();
    test_link_tab_and_order();
    std::printf("=== tab 生命周期状态机：%d PASS / %d FAIL ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
