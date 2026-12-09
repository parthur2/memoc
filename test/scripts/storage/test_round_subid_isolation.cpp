// test_round_subid_isolation.cpp —— roundlist 的 subid 隔离闸门（主会话轮与子 Agent 轮互不覆盖）
// 需求：同一会话里 subid=0 与 subid>0 的轮次是**两行**；计数口径分得清；listBy 是主会话视角、listBySub 取子 Agent 的行。
#include <cstdio>
#include <filesystem>
#include <string>

#include "storage/model/entity/round.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/project/round/round_store.h"

namespace fs = std::filesystem;

static int g_fail = 0;
static int g_total = 0;

struct Checker {
    const char* name = nullptr;
    bool ok = true;
    std::string why;
    void req(bool cond, const std::string& exp, const std::string& act) {
        if (cond) return;
        ok = false;
        if (!why.empty()) why += "; ";
        why += "expected[" + exp + "] actual[" + act + "]";
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

// 建两行同轮号的轮次行：subid=0（主会话）与 subid=5（子 Agent），并各写各的正文。
static void seedTwoSubs(agent::storage::product::RoundStore& rd, long long pid, long long conv) {
    std::string err;
    rd.ensure(pid, conv, 1, 0, 0, "m", "sys-main", "usr-main", &err);
    rd.ensure(pid, conv, 1, 5, 0, "m", "sys-sub", "usr-sub", &err);
    rd.appendContent(pid, conv, 0, 1, "MAIN_BODY", &err);
    rd.appendContent(pid, conv, 5, 1, "SUB_BODY", &err);
}

// T1：同轮号不同 subid ⇒ 两行独立，正文互不覆盖。
static void test_t1_rows_independent(agent::storage::product::RoundStore& rd, long long pid,
                                     long long conv, Checker& c) {
    std::string err;
    agent::storage::model::entity::RoundRow main, sub;
    c.req(rd.get(pid, conv, 0, 1, &main, &err), "取主会话轮", err);
    c.req(rd.get(pid, conv, 5, 1, &sub, &err), "取子 Agent 轮", err);
    c.req(main.content == "MAIN_BODY", "主会话正文没被覆盖", main.content);
    c.req(sub.content == "SUB_BODY", "子 Agent 正文没被覆盖", sub.content);
    c.req(main.round_id != sub.round_id, "两行是不同行", std::to_string(main.round_id) + "/" + std::to_string(sub.round_id));
}

// T2：countByConv 只数主会话；countByConvSub 数子 Agent；countMainByConv 只数 subid=0。
static void test_t2_counts(agent::storage::product::RoundStore& rd, long long pid, long long conv,
                           Checker& c) {
    std::string err;
    const long long byConv = rd.countByConv(pid, conv, &err);
    const long long bySub = rd.countByConvSub(pid, conv, 5, &err);
    const long long main = rd.countMainByConv(pid, conv, &err);
    const long long all = rd.countAllByConv(pid, conv, &err);
    c.req(byConv == 1, "countByConv 只数主会话 = 1", std::to_string(byConv));
    c.req(bySub == 1, "countByConvSub(5) = 1", std::to_string(bySub));
    c.req(main == 1, "countMainByConv = 1", std::to_string(main));
    c.req(all == 2, "countAllByConv（不限 subid）= 2", std::to_string(all));
}

// T3：listBy 是主会话视角（不含 subid>0）；listBySub 只含该 subid。
static void test_t3_list_views(agent::storage::product::RoundStore& rd, long long pid,
                               long long conv, Checker& c) {
    std::string err;
    const auto main = rd.listBy(pid, conv, &err);
    c.req(main.size() == 1, "listBy 只返 1 行（主会话）", std::to_string(static_cast<long long>(main.size())));
    if (!main.empty()) c.req(main[0].subid == 0, "listBy 的行 subid=0", std::to_string(main[0].subid));
    const auto sub = rd.listBySub(pid, conv, 5, &err);
    c.req(sub.size() == 1, "listBySub(5) 只返 1 行", std::to_string(static_cast<long long>(sub.size())));
    if (!sub.empty()) {
        c.req(sub[0].subid == 5, "listBySub 的行 subid=5", std::to_string(sub[0].subid));
        c.req(sub[0].round_no == 1, "listBySub 按 round_no 升序取值", std::to_string(sub[0].round_no));
    }
}

// T4：getByRowId 按全局行号取行（会话/子 Agent 不匹配 ⇒ 取不到）。
static void test_t4_get_by_row_id(agent::storage::product::RoundStore& rd, long long pid,
                                  long long conv, Checker& c) {
    std::string err;
    agent::storage::model::entity::RoundRow sub;
    c.req(rd.listBySub(pid, conv, 5, &err).size() == 1, "先确认子 Agent 有 1 行", "没有");
    const auto rows = rd.listBySub(pid, conv, 5, &err);
    if (rows.empty()) { c.req(false, "取子 Agent 行", "空"); return; }
    const long long rowId = rows[0].round_id;
    agent::storage::model::entity::RoundRow out;
    c.req(rd.getByRowId(pid, conv, 5, rowId, &out, &err), "按行号取子 Agent 行", err);
    c.req(out.content == "SUB_BODY", "取到的就是子 Agent 那行", out.content);
    c.req(!rd.getByRowId(pid, conv, 0, rowId, &out, &err), "subid 不匹配取不到", "取到了");
}

int main() {
    std::printf("== test_round_subid_isolation（轮次行的 subid 隔离）==\n");
    fs::path tmp = fs::temp_directory_path() / "memoc_round_subid_isolation_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string root = tmp.string();

    std::string err;
    auto& st = agent::storage::Storage::instance();
    if (!st.open(root, &err)) {
        std::printf("FAIL Storage::open — %s\n", err.c_str());
        return 1;
    }
    const long long pid = st.projects().ensureProject(1, (root + "/proj").c_str(), "proj", &err);
    if (pid <= 0) {
        std::printf("FAIL ensureProject — %s\n", err.c_str());
        return 1;
    }
    const long long conv = 6001;
    auto& rd = st.rounds(pid);
    seedTwoSubs(rd, pid, conv);

    { Checker c{"T1 同轮号不同 subid 互不覆盖", true, {}}; test_t1_rows_independent(rd, pid, conv, c); c.report(); }
    { Checker c{"T2 三个计数口径分得清", true, {}}; test_t2_counts(rd, pid, conv, c); c.report(); }
    { Checker c{"T3 listBy 主会话 / listBySub 子 Agent", true, {}}; test_t3_list_views(rd, pid, conv, c); c.report(); }
    { Checker c{"T4 getByRowId 按全局行号取行", true, {}}; test_t4_get_by_row_id(rd, pid, conv, c); c.report(); }

    std::printf("---- 通过 %d / 失败 %d ----\n", g_total - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}
