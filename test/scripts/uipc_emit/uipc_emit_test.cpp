// uipc_emit_test —— 「事件发射器按 sid 分槽 + RAII 守卫」的独立验证（2026-10-24）。
// 起因：发射器曾是**进程级单槽** ⇒ 两个会话并发跑时后启动的 run 抢走槽位、先结束的 run 收尾又清空 ⇒ 另一会话后续事件全丢。
// 本测试锁五件事：per-sid 槽互不干扰 / 清 A 不影响 B / 未绑定 sid 不串槽 / 旧全局槽语义不变 / RAII 守卫必解绑。
#include "uipc_emit.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>


// ---- 本测试的详细说明 ----
//   ① per-sid 槽位互不干扰：A 的事件只进 A 的槽；
//   ② 清掉 A 的槽**不影响** B（旧实现清的是全局槽 ⇒ B 直接哑掉）；
//   ③ 未绑定的 sid 不串到别人的槽；
//   ④ 旧全局槽接口语义不变（向后兼容，既有调用方逐字行为一致）；
//   ⑤ ScopedFrameEmitter：作用域退出/异常展开都必须解绑槽位（否则残留悬垂 frame 指针）。

namespace {

int g_pass = 0;
int g_fail = 0;

void check(const char* name, bool cond, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
        std::printf("  PASS  %s\n", name);
    } else {
        ++g_fail;
        std::printf("  FAIL  %s%s%s\n", name, detail.empty() ? "" : " - ", detail.c_str());
    }
}

struct Sink {
    std::vector<std::string> sids;
    std::vector<std::string> lines;
    int count = 0;
};

}  // namespace
// per-sid 槽位：A/B 互不干扰、清 A 不影响 B、未绑定 sid 不进任何槽。
static void testPerSidSlots() {
    using namespace midware;

    Sink a;
    Sink b;
    SetFrameEmitterFor("sid-A", [&a](const std::string& s, const std::string&) {
        ++a.count;
        a.sids.push_back(s);
    });
    SetFrameEmitterFor("sid-B", [&b](const std::string& s, const std::string&) {
        ++b.count;
        b.sids.push_back(s);
    });

    EmitContent("sid-A", "hello", 1, 0, 0.0, false);
    check("per-sid/A 的事件进 A 的槽", a.count == 1 && a.sids[0] == "sid-A");
    check("per-sid/A 的事件不进 B 的槽", b.count == 0);

    EmitContent("sid-B", "world", 1, 0, 0.0, false);
    check("per-sid/B 的事件进 B 的槽", b.count == 1 && b.sids[0] == "sid-B");
    check("per-sid/A 的槽不被 B 污染", a.count == 1);

    ClearFrameEmitterFor("sid-A");
    EmitContent("sid-A", "after-clear", 2, 0, 0.0, false);
    check("per-sid/清掉 A 后 A 不再收", a.count == 1);
    EmitContent("sid-B", "still-alive", 2, 0, 0.0, false);
    check("per-sid/清掉 A 不影响 B（并发会话不互掐）", b.count == 2);

    EmitContent("sid-C", "nobody", 1, 0, 0.0, false);
    check("per-sid/未绑定 sid 不进任何槽", a.count == 1 && b.count == 2);
}

// 全局槽：未绑 sid 回落全局槽、per-sid 优先于全局槽、清全局槽不影响 per-sid 槽。
static void testGlobalFallback() {
    using namespace midware;

    Sink g;
    SetFrameEmitter([&g](const std::string& s, const std::string&) {
        ++g.count;
        g.sids.push_back(s);
    });
    EmitContent("sid-D", "fallback", 1, 0, 0.0, false);
    check("全局槽/未绑 sid 回落全局槽", g.count == 1);

    Sink p;
    SetFrameEmitterFor("sid-E", [&p](const std::string&, const std::string&) { ++p.count; });
    EmitContent("sid-E", "x", 1, 0, 0.0, false);
    check("per-sid/per-sid 槽优先于全局槽", p.count == 1 && g.count == 1);

    SetFrameEmitter(nullptr);
    EmitContent("sid-E", "y", 1, 0, 0.0, false);
    check("全局槽/清空全局槽不影响 per-sid 槽", p.count == 2);
}

// tool 事件带「去重标签」：实时行与库里的历史行按**同一个**标签配对（前端去重的依据）。
//   没有标签时不带该字段 ⇒ 老事件解析不受影响。
static void testToolTag() {
    using namespace midware;

    Sink s;
    SetFrameEmitterFor("sid-T", [&s](const std::string&, const std::string& line) {
        ++s.count;
        s.lines.push_back(line);
    });

    EmitTool("sid-T", "shell", "dir /b", "{}", "out", true, 12, 3, 2,
             ToolDelta(), false, "", "", 0, false, "tag123abc456");
    check("tool 事件发出 1 条", s.count == 1);
    check("tool 事件带去重标签 tag",
          s.lines[0].find("\"tag\":\"tag123abc456\"") != std::string::npos);

    EmitTool("sid-T", "shell", "dir /b", "{}", "out", true, 12, 3, 3,
             ToolDelta(), false, "", "", 0, false, "");
    check("没有标签时不带 tag 字段", s.lines[1].find("\"tag\"") == std::string::npos);
}

// RAII 守卫：作用域退出/异常展开都要解绑槽位；reset() 后析构不得再动别人的槽。
static void testScopedFrameEmitter() {
    using namespace midware;

    Sink s;
    {
        SetFrameEmitterFor("sid-R", [&s](const std::string&, const std::string&) { ++s.count; });
        ScopedFrameEmitter guard("sid-R");
        EmitContent("sid-R", "in-scope", 1, 0, 0.0, false);
        check("守卫/作用域内事件进槽", s.count == 1);
    }
    EmitContent("sid-R", "after-scope", 2, 0, 0.0, false);
    check("守卫/作用域退出后槽位已解绑", s.count == 1);

    Sink t;
    {
        SetFrameEmitterFor("sid-X", [&t](const std::string&, const std::string&) { ++t.count; });
        ScopedFrameEmitter guard("sid-X");
        guard.reset();
        EmitContent("sid-X", "after-reset", 1, 0, 0.0, false);
        check("守卫/reset 后立即解绑", t.count == 0);
    }
    EmitContent("sid-X", "after-scope-2", 2, 0, 0.0, false);
    check("守卫/reset 后析构不再重复解绑", t.count == 0);
}

// 异常路径：守卫析构仍要解绑（否则留下指向已销毁 frame 的悬垂槽位）。
static void testScopedFrameEmitterOnThrow() {
    using namespace midware;

    Sink u;
    bool caught = false;
    try {
        SetFrameEmitterFor("sid-E1", [&u](const std::string&, const std::string&) { ++u.count; });
        ScopedFrameEmitter guard("sid-E1");
        throw std::runtime_error("boom");
    } catch (const std::exception&) {
        caught = true;
    }
    EmitContent("sid-E1", "after-throw", 1, 0, 0.0, false);
    check("守卫/异常路径也解绑（不留悬垂槽）", caught && u.count == 0);
}

int main() {
    using namespace midware;

    testPerSidSlots();
    testGlobalFallback();
    testToolTag();
    testScopedFrameEmitter();
    testScopedFrameEmitterOnThrow();

    ClearFrameEmitterFor("sid-B");
    ClearFrameEmitterFor("sid-E");
    ClearFrameEmitterFor("sid-T");

    std::printf("%s %d passed, %d failed\n", g_fail ? "FAILED" : "OK", g_pass, g_fail);
    return g_fail ? 1 : 0;
}