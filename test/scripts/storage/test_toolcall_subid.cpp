// test_toolcall_subid.cpp —— toolcalls.subid 闸门（子 Agent 的工具调用与主会话互不串）
// 需求：append 带 subid 落库；按 (会话, subid, 轮号) 取工具行时**只命中该子 Agent 的行**，
//       不串到别的会话 / 别的 subid / 同轮号的主会话行。
#include <cstdio>
#include <filesystem>
#include <string>

#include "storage/db/db_manager.h"
#include "storage/model/entity/tool_call.h"
#include "storage/product/bridge/facade/storage.h"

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

// 建一个 spec 类型的工具调用。
static agent::storage::model::ToolCallSpec makeSpec(const char* name) {
    agent::storage::model::ToolCallSpec s;
    s.tool_name = name;
    s.input = "{}";
    s.output = "ok";
    return s;
}

// T1：append 带 subid ⇒ 库里 subid 列落的就是那个值。
static void test_t1_append_subid(agent::storage::product::ToolCallStore& tc, long long pid,
                                 long long subRowId, Checker& c) {
    std::string err;
    agent::storage::model::entity::ToolCallRow row;
    c.req(tc.get(pid, subRowId, &row, &err), "读回该行", err);
    c.req(row.subid == 7, "读回的 subid=7", std::to_string(row.subid));
    auto& db = agent::storage::db::DbManager::instance().project(pid);
    const auto rows = db.query("SELECT subid FROM toolcalls WHERE toolcall_id=?",
                               {agent::storage::db::Param::n(subRowId)});
    c.req(rows.size() == 1, "库里查到该行", std::to_string(static_cast<long long>(rows.size())));
    if (!rows.empty()) {
        c.req(rows[0].get("subid") == "7", "库里的 subid 列 = 7", rows[0].get("subid"));
    }
}

// T2：listByRound 按 (会话, subid, 轮号) 过滤 —— 只命中该子 Agent 的行。
static void test_t2_list_by_round(agent::storage::product::ToolCallStore& tc, long long pid,
                                  long long conv, Checker& c) {
    std::string err;
    const auto sub = tc.listByRound(pid, conv, 7, 1, &err);
    c.req(sub.size() == 1, "subid=7/轮1 命中 1 行", std::to_string(static_cast<long long>(sub.size())));
    if (!sub.empty()) c.req(sub[0].subid == 7, "命中的行 subid=7", std::to_string(sub[0].subid));
    const auto main = tc.listByRound(pid, conv, 0, 1, &err);
    c.req(main.size() == 1, "subid=0/轮1 命中 1 行（主会话）",
          std::to_string(static_cast<long long>(main.size())));
    if (!main.empty()) c.req(main[0].subid == 0, "主会话行的 subid=0", std::to_string(main[0].subid));
}

// T3：不串到别的会话 / 别的轮号（查出来的行必须同会话同轮号）。
static void test_t3_no_cross_hit(agent::storage::product::ToolCallStore& tc, long long pid,
                                 long long conv, Checker& c) {
    std::string err;
    const auto rows = tc.listByRound(pid, conv, 7, 1, &err);
    bool clean = true;
    for (const auto& r : rows) {
        if (r.conv_id != conv || r.roundid != 1) clean = false;
    }
    c.req(clean, "命中的行都是本会话本轮号", "混进了别的会话/轮号");
    const auto otherRound = tc.listByRound(pid, conv, 7, 2, &err);
    c.req(otherRound.size() == 1, "同 subid 的另一轮单独命中 1 行",
          std::to_string(static_cast<long long>(otherRound.size())));
    if (!otherRound.empty()) {
        c.req(otherRound[0].roundid == 2, "那一行是轮号 2 的行", std::to_string(otherRound[0].roundid));
    }
}

// T4：listByMain 只取主会话（subid=0）；listBy 不限 subid。
static void test_t4_list_by_main(agent::storage::product::ToolCallStore& tc, long long pid,
                                 long long conv, Checker& c) {
    std::string err;
    const auto main = tc.listByMain(pid, conv, &err);
    c.req(main.size() == 1, "listByMain 只返主会话 1 行", std::to_string(static_cast<long long>(main.size())));
    if (!main.empty()) c.req(main[0].subid == 0, "listByMain 的行 subid=0", std::to_string(main[0].subid));
    const auto all = tc.listBy(pid, conv, &err);
    c.req(all.size() == 3, "listBy 不限 subid ⇒ 本会话 3 行（主会话 + 子 Agent 两轮）",
          std::to_string(static_cast<long long>(all.size())));
}

int main() {
    std::printf("== test_toolcall_subid（工具调用的 subid 隔离）==\n");
    fs::path tmp = fs::temp_directory_path() / "memoc_toolcall_subid_test";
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
    const long long conv = 5001;
    const long long otherConv = 5002;
    auto& tc = st.toolcalls(pid);
    const long long mainId = tc.append(pid, conv, 1, 0, 0, makeSpec("main_tool"), &err);
    const long long subId = tc.append(pid, conv, 1, 0, 7, makeSpec("sub_tool"), &err);
    tc.append(pid, otherConv, 1, 0, 7, makeSpec("other_conv_tool"), &err);
    tc.append(pid, conv, 2, 0, 7, makeSpec("other_round_tool"), &err);
    if (mainId <= 0 || subId <= 0) {
        std::printf("FAIL append — %s\n", err.c_str());
        return 1;
    }

    { Checker c{"T1 append 带 subid 落库", true, {}}; test_t1_append_subid(tc, pid, subId, c); c.report(); }
    { Checker c{"T2 listByRound 按 (会话,subid,轮号) 过滤", true, {}}; test_t2_list_by_round(tc, pid, conv, c); c.report(); }
    { Checker c{"T3 不串别的会话/轮号", true, {}}; test_t3_no_cross_hit(tc, pid, conv, c); c.report(); }
    { Checker c{"T4 listByMain 只取主会话", true, {}}; test_t4_list_by_main(tc, pid, conv, c); c.report(); }

    std::printf("---- 通过 %d / 失败 %d ----\n", g_total - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}
