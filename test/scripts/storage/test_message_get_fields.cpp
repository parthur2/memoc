// test_message_get_fields.cpp —— Worker-7 修复验证:MessageModel::get 字段对齐 MessageRow
// Bug 3 修复前:MessageModel::get 用 SELECT*,列名直接喂给 MessageRow::fromRawRow ⇒ 全部字段错位
// Bug 3 修复后:用显式 AS 列名转回,字段全对得上
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "storage/db/infra/infra.h"
#include "storage/model/entity/message.h"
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
using agent::storage::product::MessageStore;
using agent::storage::product::SessionStore;

static Storage& st = Storage::instance();
static long long pid = 0;
static std::string err;

// 用例 1:user 消息 get 字段非默认
static void test_t1_user_get_fields(MessageStore& ms, long long mid_user1, long long sid1) {
    Checker c{"T1 user get fields aligned", true, {}};
    agent::storage::model::entity::MessageRow out;
    bool ok = ms.get(pid, mid_user1, &out, &err);
    c.req(ok, "get ok", err);
    c.eqI(out.message_row_id, mid_user1, "message_row_id");
    c.eqI(out.session_id, sid1, "session_id");
    c.eqI(out.project_id, pid, "project_id");
    c.eqStr(out.role, "user", "role");
    c.eqStr(out.content, "hello-user1", "content");
    c.report();
}
// 用例 2:markStatus 后再 get,status 字段填充
static void test_t2_status_after_mark(MessageStore& ms, long long mid_user1) {
    Checker c{"T2 status field filled after markStatus", true, {}};
    bool ok = ms.markStatus(pid, mid_user1, 1, &err);
    c.req(ok, "markStatus ok", err);
    agent::storage::model::entity::MessageRow out;
    ok = ms.get(pid, mid_user1, &out, &err);
    c.req(ok, "get ok", err);
    c.req(!out.status.empty(), "status 已填", out.status);
    c.report();
}
// 用例 3:assistant 消息 get,content 应是 result 里的 "hi-from-asst"
//   (注:MessageModel::append 把 role=assistant 的 content 写到 result 列;
//    Bug 3 修复前 SELECT* 取 message 列(空),修复后 content 列 alias 拿 result)
static void test_t3_assistant_content(MessageStore& ms, long long mid_asst1, long long sid1) {
    Checker c{"T3 assistant get reads result as content", true, {}};
    agent::storage::model::entity::MessageRow out;
    bool ok = ms.get(pid, mid_asst1, &out, &err);
    c.req(ok, "get ok", err);
    c.eqI(out.message_row_id, mid_asst1, "message_row_id");
    c.eqI(out.session_id, sid1, "session_id");
    c.eqStr(out.content, "hi-from-asst", "content(result 列)");
    c.report();
}
// 用例 4:不同 session 的 message 不互串 session_id
static void test_t4_sessions_not_crossed(MessageStore& ms, long long mid_user1, long long mid_user2, long long sid1, long long sid2) {
    Checker c{"T4 distinct sessions do not cross", true, {}};
    agent::storage::model::entity::MessageRow r1, r2;
    c.req(ms.get(pid, mid_user1, &r1, &err), "get s1 msg", err);
    c.req(ms.get(pid, mid_user2, &r2, &err), "get s2 msg", err);
    c.eqI(r1.session_id, sid1, "r1.session_id=sid1");
    c.eqI(r2.session_id, sid2, "r2.session_id=sid2");
    c.req(r1.session_id != r2.session_id, "session_id 不互串", "互串");
    c.eqStr(r1.content, "hello-user1", "r1.content");
    c.eqStr(r2.content, "hello-user2", "r2.content");
    c.report();
}
int main() {
    fs::path tmp = fs::temp_directory_path() / "memoc_message_get_fields_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();

    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    pid = st.projects().ensureProject(1, "/tmp/msg_fields", "msg_fields", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));
    // 走项目库完整 DDL 建表
    {
        auto& db = agent::storage::db::DbManager::instance().project(pid);
        if (!db.execMulti(agent::storage::model::schema::kProjectDdl, &err)) {
            std::printf("FAIL kProjectDdl: %s\n", err.c_str()); return 1;
        }
    }

    auto& ms = st.messages(pid);
    auto& ss = st.sessions(pid);

    // 准备 2 个 session + 多条 message
    agent::storage::model::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "msg-fields-c1";
    spec.title = "msg-fields-s1";
    long long sid1 = ss.createSession(spec, &err);
    spec.conversation_id = "msg-fields-c2";
    spec.title = "msg-fields-s2";
    long long sid2 = ss.createSession(spec, &err);

    long long mid_user1 = ms.append(pid, sid1, "msg-fields-c1", 0,
                                    "user", "hello-user1", "", "model-x", &err);
    long long mid_user2 = ms.append(pid, sid2, "msg-fields-c2", 0,
                                    "user", "hello-user2", "", "model-x", &err);
    long long mid_asst1 = ms.append(pid, sid1, "msg-fields-c1", 0,
                                    "assistant", "hi-from-asst", "asst-summ", "model-x", &err);
    test_t1_user_get_fields(ms, mid_user1, sid1);
    test_t2_status_after_mark(ms, mid_user1);
    test_t3_assistant_content(ms, mid_asst1, sid1);
    test_t4_sessions_not_crossed(ms, mid_user1, mid_user2, sid1, sid2);

    st.close();
    std::printf("== test_message_get_fields: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}