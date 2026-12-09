// test_history_loader.cpp —— HistoryLoader 单测
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "infra/entity/message.h"

#include "storage/model/entity/message.h"
#include "storage/product/bridge/agent_api/history_loader.h"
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
    void report() {
        ++g_total;
        if (ok) std::printf("PASS %s\n", name);
        else { ++g_fail; std::printf("FAIL %s — %s\n", name, why.c_str()); }
        std::fflush(stdout);
    }
};

static std::string projDbPath(long long pid) {
    return agent::storage::Storage::instance().root() + "/1/" + std::to_string(pid) + "/project.db";
}

using agent::storage::Storage;
using agent::storage::product::bridge::HistoryLoader;
using agent::infra::MessageRole;

// 建 messagelist 表 + 3 行(失败 ⇒ 返回 1,由 main 原样透出退出码)
static int mkMessagelistDdl(long long pid) {
    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const char* ddl =
        "CREATE TABLE IF NOT EXISTS messagelist ("
        " msg_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,"
        " model_id TEXT NOT NULL DEFAULT '', agent_id INTEGER NOT NULL DEFAULT 0,"
        " conv_id INTEGER NOT NULL, message TEXT NOT NULL DEFAULT '',"
        " summary TEXT NOT NULL DEFAULT '', tasksteps TEXT NOT NULL DEFAULT '',"
        " result_summary TEXT NOT NULL DEFAULT '', result TEXT NOT NULL DEFAULT '',"
        " createtime INTEGER NOT NULL, lastupdate INTEGER NOT NULL,"
        " runstatus INTEGER NOT NULL DEFAULT 0,"
        " file_changes TEXT NOT NULL DEFAULT '[]',"
        " usage_tokens INTEGER NOT NULL DEFAULT 0, performtk REAL NOT NULL DEFAULT 0);"
        "INSERT INTO messagelist (project_id, conv_id, message, createtime, lastupdate) "
        " VALUES (1, 99, 'hello', 1, 1);"
        "INSERT INTO messagelist (project_id, conv_id, message, result, createtime, lastupdate) "
        " VALUES (1, 99, '', 'world', 2, 2);"
        "INSERT INTO messagelist (project_id, conv_id, message, createtime, lastupdate) "
        " VALUES (1, 99, 'again', 3, 3);";
    char* errm = nullptr;
    if (sqlite3_exec(pdb, ddl, nullptr, nullptr, &errm) != SQLITE_OK) {
        std::printf("FAIL ddl: %s\n", errm);
        return 1;
    }
    sqlite3_close(pdb);
    return 0;
}
// T1 拉全部(ascending)
static void test_t1_load_all_asc(HistoryLoader& loader, long long pid, std::string& err) {
    Checker c{"T1 load all asc", true, {}};
    auto msgs = loader.load(pid, 99, /*limit*/10, /*ascending*/true, &err);
    c.eqI((long long)msgs.size(), 3, "msg count");
    c.report();
}
// T2 limit=2(asc)
static void test_t2_limit2(HistoryLoader& loader, long long pid, std::string& err) {
    Checker c{"T2 limit=2", true, {}};
    auto msgs = loader.load(pid, 99, 2, true, &err);
    c.eqI((long long)msgs.size(), 2, "limit=2");
    c.report();
}
// T3 descending
static void test_t3_load_desc(HistoryLoader& loader, long long pid, std::string& err) {
    Checker c{"T3 load desc", true, {}};
    auto msgs = loader.load(pid, 99, 10, /*ascending*/false, &err);
    c.eqI((long long)msgs.size(), 3, "desc count");
    c.report();
}
// T4 限 limit=1(asc,取最新一条 user 消息)
static void test_t4_limit1(HistoryLoader& loader, long long pid, std::string& err) {
    Checker c{"T4 limit=1 picks last asc", true, {}};
    auto msgs = loader.load(pid, 99, 1, true, &err);
    c.eqI((long long)msgs.size(), 1, "limit=1 → 1 row");
    // 升序 limit=1 → 第一条 'hello'
    c.req(!msgs.empty() && msgs[0].content == "hello",
          "first content=hello",
          msgs.empty() ? "(empty)" : msgs[0].content);
    c.report();
}
int main() {

    fs::path tmp = fs::temp_directory_path() / "memoc_history_loader_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();
    Storage& st = Storage::instance();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    std::string err;
    long long pid = st.projects().ensureProject(1, "/tmp/hl", "hl", &err);
    fs::create_directories(root + "/1/" + std::to_string(pid));

    int rc = mkMessagelistDdl(pid);
    if (rc) return rc;


    HistoryLoader loader;

    test_t1_load_all_asc(loader, pid, err);
    test_t2_limit2(loader, pid, err);
    test_t3_load_desc(loader, pid, err);
    test_t4_limit1(loader, pid, err);

    st.close();
    std::printf("== history_loader: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}
