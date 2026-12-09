// test_message_queue.cpp —— 会话消息队列(messagequeuelist) + roundlist.insert_msg 闸门
// 覆盖:入队顺序与 sort 递增 / 改内容 / 改标记位 / 删单行 / 批量删只删本会话 / 会话隔离 /
//       roundlist.insert_msg 按 messageId 定位第一行轮次写入
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "storage/db/infra/infra.h"
#include "storage/model/entity/round.h"
#include "storage/model/schema/project_schema.h"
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
    void eqI(long long got, long long want, const std::string& what) {
        req(got == want, what + "=" + std::to_string(want), std::to_string(got));
    }
    void eqStr(const std::string& got, const std::string& want, const std::string& what) {
        req(got == want, what + "=" + want, got);
    }
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

using agent::storage::Storage;
using agent::storage::product::MessageQueueStore;

static Storage& st = Storage::instance();
static long long pid = 0;
static std::string err;
static long long q1 = 0, q2 = 0, q3 = 0;

// 用例 1:入队 3 条,list 按 sort 升序且 sort 逐项递增
static void test_t1_enqueue_order(MessageQueueStore& qs, long long sid1) {
    Checker c{"T1 enqueue order and sort grow", true, {}};
    q1 = qs.add(pid, sid1, 101, 1, "第一条", &err);
    q2 = qs.add(pid, sid1, 102, 1, "第二条", &err);
    q3 = qs.add(pid, sid1, 103, 1, "第三条", &err);
    c.req(q1 > 0 && q2 > 0 && q3 > 0, "三次入队都成功", err);
    auto rows = qs.list(pid, sid1, &err);
    c.req(rows.size() == 3, "3 行", std::to_string(rows.size()));
    if (rows.size() == 3) {
        c.eqStr(rows[0].message, "第一条", "rows[0].message");
        c.eqStr(rows[1].message, "第二条", "rows[1].message");
        c.eqStr(rows[2].message, "第三条", "rows[2].message");
        c.eqI(rows[0].sort, 1, "rows[0].sort");
        c.eqI(rows[1].sort, 2, "rows[1].sort");
        c.eqI(rows[2].sort, 3, "rows[2].sort");
        c.eqI(rows[0].mid, 101, "rows[0].mid");
        c.eqI(rows[1].mid, 102, "rows[1].mid");
        c.eqI(rows[0].msgtype, 1, "rows[0].msgtype");
        c.eqI(rows[0].msgqueue_id, q1, "rows[0].id");
    }
    c.report();
}
// 用例 2:改内容
static void test_t2_update_message(MessageQueueStore& qs, long long sid1) {
    Checker c{"T2 update message", true, {}};
    c.req(qs.updateMessage(pid, sid1, q1, "改过的第一条", &err), "update ok", err);
    auto rows = qs.list(pid, sid1, &err);
    c.req(!rows.empty(), "list 非空", "空");
    if (!rows.empty()) c.eqStr(rows[0].message, "改过的第一条", "rows[0].message");
    c.report();
}
// 用例 3:改标记位(插入模式)
static void test_t3_set_flag(MessageQueueStore& qs, long long sid1) {
    Checker c{"T3 set flag to insert mode", true, {}};
    c.req(qs.setFlag(pid, sid1, q2, 1, &err), "setFlag ok", err);
    auto rows = qs.list(pid, sid1, &err);
    bool found = false;
    for (const auto& r : rows) if (r.msgqueue_id == q2) { found = true; c.eqI(r.msgflag, 1, "msgflag"); }
    c.req(found, "找到 q2", "没找到");
    c.report();
}
// 用例 4:删单行
static void test_t4_remove_one(MessageQueueStore& qs, long long sid1) {
    Checker c{"T4 remove one row", true, {}};
    c.req(qs.remove(pid, sid1, q1, &err), "remove ok", err);
    auto rows = qs.list(pid, sid1, &err);
    c.eqI(static_cast<long long>(rows.size()), 2, "剩余行数");
    c.report();
}
// 用例 5:批量删只删本会话的
static void test_t5_remove_by_ids_scoped(MessageQueueStore& qs, long long sid1, long long sid2) {
    Checker c{"T5 removeByIds scoped to conversation", true, {}};
    const long long other = qs.add(pid, sid2, 201, 1, "别的会话", &err);
    c.req(qs.removeByIds(pid, sid1, {q2, q3}, &err), "removeByIds ok", err);
    auto rows1 = qs.list(pid, sid1, &err);
    auto rows2 = qs.list(pid, sid2, &err);
    c.eqI(static_cast<long long>(rows1.size()), 0, "本会话剩余");
    c.eqI(static_cast<long long>(rows2.size()), 1, "别的会话剩余");
    if (!rows2.empty()) c.eqI(rows2[0].msgqueue_id, other, "别的会话那行没被动");
    c.report();
}
// 用例 6:会话隔离(入队后互不可见)
static void test_t6_conversation_isolation(MessageQueueStore& qs, long long sid1, long long sid2) {
    Checker c{"T6 conversation isolation on list", true, {}};
    qs.add(pid, sid1, 301, 1, "会话一的", &err);
    qs.add(pid, sid2, 302, 1, "会话二的", &err);
    auto rows1 = qs.list(pid, sid1, &err);
    auto rows2 = qs.list(pid, sid2, &err);
    c.eqI(static_cast<long long>(rows1.size()), 1, "会话一行数");
    c.eqI(static_cast<long long>(rows2.size()), 2, "会话二行数");
    if (!rows1.empty()) c.eqI(rows1[0].mid, 301, "会话一的 mid");
    c.report();
}
// 用例 7:roundlist.insert_msg 按 messageId 定位第一行轮次
static void test_t7_insert_msg_first_round(MessageQueueStore& qs, long long sid1) {
    Checker c{"T7 insert_msg written to first round only", true, {}};
    auto& rs = st.rounds(pid);
    const long long msgId = 9001;
    rs.ensure(pid, sid1, 1, 0, msgId, "model-x", "sys", "user-1", &err);
    rs.ensure(pid, sid1, 2, 0, msgId, "model-x", "sys", "user-2", &err);
    c.req(rs.setInsertMsgByMessage(pid, sid1, msgId, "插入的补充信息", &err),
          "setInsertMsgByMessage ok", err);
    agent::storage::model::entity::RoundRow row1, row2;
    const bool ok1 = rs.get(pid, sid1, 0, 1, &row1, &err);
    const bool ok2 = rs.get(pid, sid1, 0, 2, &row2, &err);
    c.req(ok1, "取到第 1 轮", err);
    c.req(ok2, "取到第 2 轮", err);
    c.eqStr(row1.insert_msg, "插入的补充信息", "第 1 轮 insert_msg");
    c.eqStr(row2.insert_msg, "", "第 2 轮 insert_msg(不该写)");
    c.report();
}
int main() {
    fs::path tmp = fs::temp_directory_path() / "memoc_message_queue_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string root = tmp.string();

    Storage& st = Storage::instance();
    if (!st.open(root, &err)) { std::printf("FAIL open: %s\n", err.c_str()); return 1; }
    pid = st.projects().ensureProject(1, "/tmp/msg_queue", "msg_queue", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));

    auto& qs = st.messageQueues(pid);
    auto& ss = st.sessions(pid);

    agent::storage::model::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "mq-c1";
    spec.title = "mq-s1";
    const long long sid1 = ss.createSession(spec, &err);
    spec.conversation_id = "mq-c2";
    spec.title = "mq-s2";
    const long long sid2 = ss.createSession(spec, &err);
    if (sid1 <= 0 || sid2 <= 0) { std::printf("FAIL createSession: %s\n", err.c_str()); return 1; }
    test_t1_enqueue_order(qs, sid1);
    test_t2_update_message(qs, sid1);
    test_t3_set_flag(qs, sid1);
    test_t4_remove_one(qs, sid1);
    test_t5_remove_by_ids_scoped(qs, sid1, sid2);
    test_t6_conversation_isolation(qs, sid1, sid2);
    test_t7_insert_msg_first_round(qs, sid1);

    st.close();
    std::printf("== test_message_queue: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
