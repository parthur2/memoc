// test_round_key_space.cpp —— 轮次行「键空间」闸门:业务键 (convId, subid, round_no) 唯一寻址
// roundlist 有两套键:id(项目内全局自增 PK)与 round_no(会话累计轮号),第 2 个会话起两者错位
// ⇒ 任何「拿轮号当行号用」的路径都会把正文/思考写到别的会话的行上;本测试逐条钉死。
#include <cstdio>
#include <filesystem>
#include <string>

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

static std::string projDbPath(long long pid) {
    return agent::storage::Storage::instance().root() + "/1/" + std::to_string(pid) + "/project.db";
}

static long long scalarInt(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    long long r = -1;
    if (sqlite3_step(st) == SQLITE_ROW) r = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return r;
}

static std::string scalarStr(sqlite3* db, const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return "";
    }
    std::string r;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* t = sqlite3_column_text(st, 0);
        if (t) r = (const char*)t;
    }
    sqlite3_finalize(st);
    return r;
}

using agent::storage::Storage;
using agent::storage::model::entity::RoundRow;
using agent::storage::product::RoundStore;

static Storage& st = Storage::instance();
static long long pid = 0;
static std::string err;
static const long long cidA = 7001;
static const long long cidB = 7002;

// 造一个「没有 round_no 列」的老库(含一行老数据)
static void mkOldDbFile(const std::string& oldPath) {
    sqlite3* p = nullptr;
    sqlite3_open(oldPath.c_str(), &p);
    sqlite3_exec(p,
        "CREATE TABLE IF NOT EXISTS roundlist ("
        " round_id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL,"
        " conv_id INTEGER NOT NULL, subid INTEGER NOT NULL DEFAULT 0,"
        " msg_id INTEGER NOT NULL DEFAULT 0,"
        " model_id TEXT NOT NULL DEFAULT '',"
        " systemmsg TEXT NOT NULL DEFAULT '', usermsg TEXT NOT NULL DEFAULT '',"
        " think TEXT NOT NULL DEFAULT '', content TEXT NOT NULL DEFAULT '',"
        " createtime INTEGER NOT NULL, lastupdate INTEGER NOT NULL,"
        " usage_tokens INTEGER NOT NULL DEFAULT 0, performtk REAL NOT NULL DEFAULT 0);"
        "INSERT INTO roundlist(project_id, conv_id, subid, msg_id, model_id, systemmsg,"
        " usermsg, think, content, createtime, lastupdate, usage_tokens, performtk)"
        " VALUES (1, 8888, 0, 5, 'm', 'old', 'u', 'oldthink', 'oldcontent', 1, 1, 0, 0);",
        nullptr, nullptr, nullptr);
    sqlite3_close(p);
}
    // T1 两个会话交错写同轮号 ⇒ 正文/思考各归各行
static void test_t1_two_sessions(RoundStore& rd) {
    Checker c{"T1 两会话同轮号交错写不串行", true, {}};
    bool ok = true;
    std::string why;
    for (int r = 1; r <= 3; ++r) {
        ok = ok && rd.ensure(pid, cidA, r, 0, 100 + r, "m", "sysA", "usrA", &err) > 0;
        ok = ok && rd.ensure(pid, cidB, r, 0, 200 + r, "m", "sysB", "usrB", &err) > 0;
        ok = ok && rd.appendContent(pid, cidA, 0, r, "A" + std::to_string(r), &err);
        ok = ok && rd.appendContent(pid, cidB, 0, r, "B" + std::to_string(r), &err);
        ok = ok && rd.appendThink(pid, cidA, 0, r, "tA" + std::to_string(r), &err);
        ok = ok && rd.appendThink(pid, cidB, 0, r, "tB" + std::to_string(r), &err);
        RoundRow ra, rb;
        ok = ok && rd.get(pid, cidA, 0, r, &ra, &err);
        ok = ok && rd.get(pid, cidB, 0, r, &rb, &err);
        if (ra.content != "A" + std::to_string(r) || ra.think != "tA" + std::to_string(r)) {
            ok = false;
            why += "A轮" + std::to_string(r) + " content=" + ra.content + " think=" + ra.think + "; ";
        }
        if (rb.content != "B" + std::to_string(r) || rb.think != "tB" + std::to_string(r)) {
            ok = false;
            why += "B轮" + std::to_string(r) + " content=" + rb.content + " think=" + rb.think + "; ";
        }
    }
    c.req(ok, "A/B 两会话 3 轮正文与思考各归各行", why);
    c.report();
}
    // T2 行 id ≠ 轮号（两套键确实不同）
static void test_t2_rowid_vs_roundno(RoundStore& rd) {
    Checker c{"T2 行 id 与轮号不是同一套键", true, {}};
    RoundRow rb;
    c.req(rd.get(pid, cidB, 0, 1, &rb, &err), "get B 轮1", err);
    c.eqI(rb.round_no, 1, "round_no 落库=轮号");
    c.req(rb.round_id != rb.round_no,
          "行 id 不等于轮号（两套键确实不同）",
          "id=" + std::to_string(rb.round_id) + " round_no=" + std::to_string(rb.round_no));
    c.report();
}
    // T3 同业务键 ensure 幂等
static void test_t3_ensure_idempotent(RoundStore& rd) {
    Checker c{"T3 同业务键 ensure 幂等", true, {}};
    const long long cidC = 7005;
    long long id1 = rd.ensure(pid, cidC, 1, 0, 111, "m", "sys1", "usr1", &err);
    rd.appendContent(pid, cidC, 0, 1, "C1", &err);
    long long id2 = rd.ensure(pid, cidC, 1, 0, 222, "m2", "sys2", "usr2", &err);
    c.req(id1 > 0 && id1 == id2, "同业务键返回同一行 id",
          "id1=" + std::to_string(id1) + " id2=" + std::to_string(id2));
    RoundRow r;
    c.req(rd.get(pid, cidC, 0, 1, &r, &err), "get C 轮1", err);
    c.eqI(r.msg_id, 222, "messageId 被覆盖");
    c.eqStr(r.systemmsg, "sys2", "systemmsg 被覆盖");
    c.eqStr(r.content, "C1", "content 不被信封覆盖");
    // messageId=0 表示「本轮没有消息 id」⇒ 不覆盖已有归属
    rd.ensure(pid, cidC, 1, 0, 0, "m3", "sys3", "usr3", &err);
    c.req(rd.get(pid, cidC, 0, 1, &r, &err), "get C 轮1 again", err);
    c.eqI(r.msg_id, 222, "messageId=0 不覆盖");
    c.report();
}
    // T4 setToolCalls / setSection 按业务键落位
static void test_t4_toolcalls_section(RoundStore& rd) {
    Checker c{"T4 toolcalls/section 按业务键落位", true, {}};
    c.req(rd.setToolCalls(pid, cidA, 0, 2, "[{\"n\":\"x\"}]", &err), "setToolCalls", err);
    c.req(rd.setSection(pid, cidB, 0, 2, "<section/>", &err), "setSection", err);
    RoundRow ra, rb;
    c.req(rd.get(pid, cidA, 0, 2, &ra, &err), "get A 轮2", err);
    c.req(rd.get(pid, cidB, 0, 2, &rb, &err), "get B 轮2", err);
    c.eqStr(ra.toolcalls, "[{\"n\":\"x\"}]", "A.toolcalls");
    c.eqStr(ra.section, "", "A.section 未被 B 污染");
    c.eqStr(rb.section, "<section/>", "B.section");
    c.eqStr(rb.toolcalls, "", "B.toolcalls 未被 A 污染");
    c.report();
}
    // T5 同会话同轮号、不同 subid ⇒ 各自独立行
static void test_t5_subid_isolation(RoundStore& rd) {
    Checker c{"T5 subid 隔离同轮号", true, {}};
    long long id_main = rd.ensure(pid, cidA, 1, 0, 0, "m", "main", "mu", &err);
    long long id_sub = rd.ensure(pid, cidA, 1, 5, 0, "m", "sub", "su", &err);
    c.req(id_main > 0 && id_sub > 0 && id_main != id_sub,
          "主会话行与子 agent 行分开",
          "main=" + std::to_string(id_main) + " sub=" + std::to_string(id_sub));
    c.req(rd.appendThink(pid, cidA, 5, 1, "subthink", &err), "appendThink(subid=5)", err);
    RoundRow rm, rs;
    c.req(rd.get(pid, cidA, 0, 1, &rm, &err), "get subid=0", err);
    c.req(rd.get(pid, cidA, 5, 1, &rs, &err), "get subid=5", err);
    c.eqI(rm.subid, 0, "主行 subid");
    c.eqI(rs.subid, 5, "子行 subid");
    c.eqStr(rs.think, "subthink", "子行 think");
    c.eqStr(rm.think, "tA1", "主行 think 未被子行污染");
    c.report();
}
    // T6 get / markEnd 按业务键
static void test_t6_get_markend(RoundStore& rd) {
    Checker c{"T6 get/markEnd 按业务键", true, {}};
    RoundRow r;
    c.req(rd.get(pid, cidA, 0, 3, &r, &err), "get A 轮3", err);
    c.eqStr(r.content, "A3", "A 轮3 正文");
    const long long end_ts = 7777777777000LL;
    c.req(rd.markEnd(pid, cidA, 0, 3, end_ts, &err), "markEnd", err);
    c.req(rd.get(pid, cidA, 0, 3, &r, &err), "get after markEnd", err);
    c.eqI(r.lastupdate, end_ts, "lastupdate=end_ts");
    // 不存在的轮号 ⇒ false
    RoundRow bogus;
    c.req(!rd.get(pid, cidA, 0, 99999, &bogus, &err), "不存在轮号应返回 false", "found");
    // 拿 B 的会话查 A 的轮号 ⇒ 找不到
    c.req(!rd.get(pid, cidB, 0, 99999, &bogus, &err), "跨会话查不存在应返回 false", "found");
    c.report();
}
    // T7 listBy 按会话过滤（老实现无 WHERE ⇒ 返回全库行）
static void test_t7_listby_conv_filter(RoundStore& rd) {
    Checker c{"T7 listBy 按会话过滤", true, {}};
    auto rowsA = rd.listBy(pid, cidA, &err);
    bool onlyA = !rowsA.empty();
    for (const auto& r : rowsA) {
        if (r.conv_id != cidA) onlyA = false;
    }
    c.req(onlyA, "listBy 只返回本会话的行", "混入了别的会话");
    c.report();
}
    // T8 listByMessageIds 的 conv_round = round_no；老行(round_no=0) 回落会话内序号
static void test_t8_conv_round_mapping(RoundStore& rd) {
    Checker c{"T8 conv_round 取 round_no / 老行回落序号", true, {}};
    // 老行：直接插一行 round_no=0（模拟本轮改造前写的行）
    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    sqlite3_exec(pdb,
        "INSERT INTO roundlist(project_id, conv_id, subid, msg_id, round_no, model_id,"
        " systemmsg, usermsg, think, content, createtime, lastupdate, usage_tokens, performtk)"
        " VALUES (1, 7003, 0, 555, 0, 'm', 'legacy', 'u', 'legacythink', 'legacycontent', 1, 1, 0, 0)",
        nullptr, nullptr, nullptr);
    sqlite3_close(pdb);

    auto rows = rd.listByMessageIds(pid, {555, 101}, &err);
    bool foundNew = false, foundLegacy = false;
    long long newRound = 0, legacyRound = 0;
    for (const auto& r : rows) {
        if (r.msg_id == 101) { foundNew = true; newRound = r.conv_round; }
        if (r.msg_id == 555) { foundLegacy = true; legacyRound = r.conv_round; }
    }
    c.req(foundNew, "新行应被 listByMessageIds 命中", "missing");
    c.eqI(newRound, 1, "新行 conv_round=round_no");
    c.req(foundLegacy, "老行应被 listByMessageIds 命中", "missing");
    c.req(legacyRound >= 1, "老行 conv_round 回落会话内序号", std::to_string(legacyRound));
    c.report();
}
// T9 老库迁移:DDL 在**补列之前**跑 ⇒ DDL 里的索引语句不能引用新列
//    (否则老库 open 直接失败 ⇒ 会话建不出来)。这里造一个「没有 round_no 列」的老库,
//    走 DbManager::project(pid) 触发 schema 钩子,验:能打开 + 补上列 + 建上索引 + 老数据还在。
static void test_t9_old_db_migrate(Storage& st, const std::string& root) {
    Checker c{"T9 老库补列 + 建索引（DDL 不引用未补的列）", true, {}};
    const long long pidOld = st.projects().ensureProject(1, "/tmp/old_db", "old_db", &err);
    const std::string oldPath = root + "/1/" + std::to_string(pidOld) + "/project.db";
    fs::create_directories(root + "/1/" + std::to_string(pidOld));
    mkOldDbFile(oldPath);
    bool opened = true;
    std::string why;
    try {
        auto& db = agent::storage::db::DbManager::instance().project(pidOld);
        db.query("SELECT COUNT(*) FROM roundlist", {}, &err);
    } catch (const std::exception& e) {
        opened = false;
        why = e.what();
    }
    c.req(opened, "老库应能打开（DDL 不引用尚未补的列）", why);

    sqlite3* p = nullptr;
    sqlite3_open(oldPath.c_str(), &p);
    bool has_col = false, has_idx = false;
    sqlite3_stmt* stm = nullptr;
    if (sqlite3_prepare_v2(p, "PRAGMA table_info(roundlist)", -1, &stm, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stm) == SQLITE_ROW) {
            if (std::string((const char*)sqlite3_column_text(stm, 1)) == "round_no") has_col = true;
        }
    }
    sqlite3_finalize(stm);
    stm = nullptr;
    if (sqlite3_prepare_v2(p,
            "SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name='idx_round_no'",
            -1, &stm, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stm) == SQLITE_ROW) has_idx = sqlite3_column_int(stm, 0) > 0;
    }
    sqlite3_finalize(stm);
    long long oldRows = scalarInt(p, "SELECT COUNT(*) FROM roundlist");
    std::string oldThink = scalarStr(p, "SELECT think FROM roundlist WHERE conv_id=8888 LIMIT 1");
    sqlite3_close(p);
    c.req(has_col, "老库应补上 round_no 列", "缺列");
    c.req(has_idx, "老库应建上 idx_round_no 索引", "缺索引");
    c.eqI(oldRows, 1, "老数据行数不变");
    c.eqStr(oldThink, "oldthink", "老数据内容不变");
    c.report();
}
    // T10 countAllByConv：按**会话**过滤、**不限 subid**
static void test_t10_count_by_conv(RoundStore& rd) {
    Checker c{"T10 countAllByConv 按会话过滤且不限 subid", true, {}};
    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const long long allRows = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist");
    const long long aAll = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=7001");
    const long long aMain = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=7001 AND subid=0");
    const long long bAll = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=7002");
    sqlite3_close(pdb);

    c.eqI(rd.countAllByConv(pid, 7001, &err), aAll, "countAllByConv(A) == 库里 A 的行数");
    c.eqI(rd.countAllByConv(pid, 7002, &err), bAll, "countAllByConv(B) == 库里 B 的行数");
    c.req(rd.countAllByConv(pid, 7001, &err) != allRows,
          "countAllByConv 必须按会话过滤（不能等于全库行数）",
          "全库=" + std::to_string(allRows) + " A=" + std::to_string(aAll));
    c.eqI(rd.countByConv(pid, 7001, &err), aMain, "countByConv(A) == 库里 A 的主会话行数");
    c.req(rd.countAllByConv(pid, 7001, &err) > rd.countByConv(pid, 7001, &err),
          "countAllByConv（不限 subid）必须 > countByConv（只数主会话 subid=0）",
          "all=" + std::to_string(aAll) + " main=" + std::to_string(aMain));
    c.eqI(rd.countAllByConv(pid, 999999, &err), 0, "不存在的会话 ⇒ 0");
    c.eqI(rd.countAllByConv(pid, 0, &err), 0, "非法会话行号(0) ⇒ 0（不是全库行数）");
    c.report();
}
    // T11 countByMessageId：按**消息**过滤（父级 = messagelist.id 自增 id）
static void test_t11_count_by_message(RoundStore& rd) {
    Checker c{"T11 countByMessageId 按消息过滤", true, {}};
    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const long long allRows = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist");
    const long long m101 = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist WHERE msg_id=101");
    const long long m555 = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist WHERE msg_id=555");
    const long long m0 = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist WHERE msg_id=0");
    sqlite3_close(pdb);

    c.eqI(rd.countByMessageId(pid, 101, &err), m101, "countByMessageId(101) == 库里 messageId=101 的行数");
    c.eqI(rd.countByMessageId(pid, 555, &err), m555, "countByMessageId(555) == 库里 messageId=555 的行数（老行）");
    c.req(rd.countByMessageId(pid, 101, &err) != allRows,
          "countByMessageId 必须按消息过滤（不能等于全库行数）",
          "全库=" + std::to_string(allRows));
    c.eqI(rd.countByMessageId(pid, 999999, &err), 0, "不存在的消息 ⇒ 0");
    // 🔴 messageId=0 的行 = 「该轮没有关联消息」⇒ 不属于任何一条真实消息
    c.req(m0 > 0, "前置条件自证：库里存在 messageId=0 的行", std::to_string(m0));
    c.eqI(rd.countByMessageId(pid, 0, &err), 0, "messageId<=0 ⇒ 0（不能把「无消息轮」算进来）");
    c.report();
}
    // T12 父级不同 ⇒ 口径不同：会话口径 ≠ 消息口径，不可互相替代
static void test_t12_conv_vs_message_scope(RoundStore& rd) {
    Checker c{"T12 会话口径与消息口径不可互相替代", true, {}};
    const long long convA = rd.countAllByConv(pid, 7001, &err);
    const long long msgSum = rd.countByMessageId(pid, 101, &err)
                           + rd.countByMessageId(pid, 102, &err)
                           + rd.countByMessageId(pid, 103, &err);
    c.eqI(msgSum, 3, "A 的三条消息各 1 轮");
    c.req(convA > msgSum,
          "会话口径应多于消息口径之和（多出来的是无消息的子 agent 轮）",
          "conv=" + std::to_string(convA) + " msgSum=" + std::to_string(msgSum));
    c.req(rd.countByMessageId(pid, 101, &err) != convA,
          "单条消息的轮数 ≠ 整个会话的轮数", "两者相同");
    c.report();
}
    // T13 压缩行与普通轮同号共存（两行独立，字段各自完整）
static void test_t13_compress_row_coexist(RoundStore& rd) {
    Checker c{"T13 压缩行与普通轮同号共存且互不覆盖", true, {}};
    const long long cidD = 7010;
    const long long normal_id = rd.ensure(pid, cidD, 7, 0, 700, "m", "sysN", "usrN", &err);
    c.req(normal_id > 0, "普通轮建行", err);
    agent::storage::model::entity::CompressRoundSpec spec;
    spec.model_id = "m_c";
    spec.systemmsg = "sysC";
    spec.usermsg = "usrC";
    spec.think = "thinkC";
    spec.content = "summaryC";
    spec.usage_json = "{\"compress\":{\"material_pct\":25.6}}";
    spec.usage_tokens = 77;
    spec.performtk = 1.25;
    const long long comp_id = rd.insertCompressRound(pid, cidD, 7, 0, 700, spec, &err);
    c.req(comp_id > 0, "压缩行建行", err);
    c.req(comp_id != normal_id, "压缩行与普通行是**两行**",
          "normal=" + std::to_string(normal_id) + " comp=" + std::to_string(comp_id));

    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const long long n0 = scalarInt(pdb,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=7010 AND rtype=0");
    const long long n1 = scalarInt(pdb,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=7010 AND rtype=1");
    const std::string cType = scalarStr(pdb,
        "SELECT rtype FROM roundlist WHERE conv_id=7010 AND round_id=" + std::to_string(comp_id));
    sqlite3_close(pdb);
    c.eqI(n0, 1, "普通轮行数");
    c.eqI(n1, 1, "压缩行行数");
    c.eqStr(cType, "1", "压缩行 rtype");
    c.report();
}
    // T14 普通轮的写入**不碰**压缩行（appendContent / appendThink / setUsage / setCompressedCtx）
static void test_t14_normal_write_no_pollute(RoundStore& rd) {
    Checker c{"T14 普通轮写入不污染压缩行", true, {}};
    const long long cidD = 7010;
    c.req(rd.appendContent(pid, cidD, 0, 7, "NORMAL_BODY", &err), "appendContent", err);
    c.req(rd.appendThink(pid, cidD, 0, 7, "NORMAL_THINK", &err), "appendThink", err);
    c.req(rd.setUsage(pid, cidD, 0, 7, "{\"v\":1}", &err), "setUsage", err);
    c.req(rd.setCompressedCtx(pid, cidD, 0, 7, "NORMAL_CTX", &err), "setCompressedCtx", err);
    c.req(rd.updateLLM(pid, cidD, 0, 7, "NORMAL_SYS2", "NORMAL_USR2", 5, 1.0, &err),
          "updateLLM", err);

    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const std::string cContent = scalarStr(pdb,
        "SELECT content FROM roundlist WHERE conv_id=7010 AND rtype=1");
    const std::string cThink = scalarStr(pdb,
        "SELECT think FROM roundlist WHERE conv_id=7010 AND rtype=1");
    const std::string cUsage = scalarStr(pdb,
        "SELECT usage FROM roundlist WHERE conv_id=7010 AND rtype=1");
    const std::string cCtx = scalarStr(pdb,
        "SELECT compressed_ctx FROM roundlist WHERE conv_id=7010 AND rtype=1");
    const std::string cSys = scalarStr(pdb,
        "SELECT systemmsg FROM roundlist WHERE conv_id=7010 AND rtype=1");
    const std::string nContent = scalarStr(pdb,
        "SELECT content FROM roundlist WHERE conv_id=7010 AND rtype=0");
    sqlite3_close(pdb);
    c.eqStr(cContent, "summaryC", "压缩行 content 未被普通轮正文污染");
    c.eqStr(cThink, "thinkC", "压缩行 think 未被普通轮思考污染");
    c.eqStr(cUsage, "{\"compress\":{\"material_pct\":25.6}}", "压缩行 usage 未被覆盖");
    c.eqStr(cCtx, "", "压缩行 compressed_ctx 未被覆盖");
    c.eqStr(cSys, "sysC", "压缩行 systemmsg 未被覆盖");
    c.eqStr(nContent, "NORMAL_BODY", "普通轮正文写在自己那行");
    c.report();
}
    // T15 计数一律排除压缩行（压缩行不是一次执行轮）
static void test_t15_count_excludes_compress(RoundStore& rd) {
    Checker c{"T15 计数排除压缩行", true, {}};
    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const long long dbAll = scalarInt(pdb, "SELECT COUNT(*) FROM roundlist WHERE conv_id=7010");
    const long long dbNormal = scalarInt(pdb,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=7010 AND rtype=0");
    const long long dbComp = scalarInt(pdb,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=7010 AND rtype=1");
    sqlite3_close(pdb);
    c.req(dbComp > 0, "前置条件自证：库里存在压缩行", std::to_string(dbComp));
    c.eqI(rd.countAllByConv(pid, 7010, &err), dbNormal, "countAllByConv 只数普通轮");
    c.eqI(rd.countByConv(pid, 7010, &err), dbNormal, "countByConv 只数普通轮");
    c.eqI(rd.countByMessageId(pid, 700, &err), dbNormal, "countByMessageId 只数普通轮");
    c.req(dbAll == dbNormal + dbComp, "库里确实是普通轮 + 压缩行两行", "口径不符");
    c.report();
}
    // T16 历史回放的逐轮正文**不含**压缩行（否则摘要被拼进助手正文）
static void test_t16_history_no_compress(RoundStore& rd) {
    Checker c{"T16 listByMessageIds 不含压缩行", true, {}};
    auto rows = rd.listByMessageIds(pid, {700}, &err);
    bool hasComp = false;
    long long normalRows = 0;
    for (const auto& r : rows) {
        if (r.rtype == 1) hasComp = true;
        if (r.rtype == 0) ++normalRows;
    }
    c.req(!hasComp, "压缩行不得出现在历史回放的逐轮正文里", "混进来了");
    c.eqI(normalRows, 1, "普通轮行数");
    c.report();
}
    // T17 压缩行幂等：同一 (convId, subid, round_no) 重复写 ⇒ 同一行、载荷被覆盖
static void test_t17_compress_idempotent(RoundStore& rd) {
    Checker c{"T17 压缩行幂等（同键覆盖不新建）", true, {}};
    const long long cidD = 7010;
    agent::storage::model::entity::CompressRoundSpec spec2;
    spec2.model_id = "m_c2";
    spec2.systemmsg = "sysC2";
    spec2.usermsg = "usrC2";
    spec2.think = "thinkC2";
    spec2.content = "summaryC2";
    spec2.usage_json = "{\"compress\":{\"material_pct\":1.0}}";
    spec2.usage_tokens = 88;
    spec2.performtk = 2.5;
    const long long id2 = rd.insertCompressRound(pid, cidD, 7, 0, 700, spec2, &err);
    sqlite3* pdb = nullptr;
    sqlite3_open(projDbPath(pid).c_str(), &pdb);
    const long long cnt = scalarInt(pdb,
        "SELECT COUNT(*) FROM roundlist WHERE conv_id=7010 AND rtype=1");
    const std::string content = scalarStr(pdb,
        "SELECT content FROM roundlist WHERE conv_id=7010 AND rtype=1");
    sqlite3_close(pdb);
    c.eqI(cnt, 1, "同键压缩行仍然只有一行");
    c.eqStr(content, "summaryC2", "载荷被覆盖成最新一次");
    c.req(id2 > 0, "返回行 id", err);
    c.report();
}
    // T18 listBy 含压缩行（树视图要拿到它）+ get 只返回普通轮
static void test_t18_listby_includes_compress(RoundStore& rd) {
    Checker c{"T18 listBy 含压缩行 / get 只返普通轮", true, {}};
    auto rows = rd.listBy(pid, 7010, &err);
    bool hasComp = false, hasNormal = false;
    for (const auto& r : rows) {
        if (r.rtype == 1) hasComp = true;
        if (r.rtype == 0) hasNormal = true;
    }
    c.req(hasComp, "listBy 必须带出压缩行（日志页树要画压缩标签）", "没带出来");
    c.req(hasNormal, "listBy 必须带出普通轮", "没带出来");
    RoundRow r;
    c.req(rd.get(pid, 7010, 0, 7, &r, &err), "get 普通轮", err);
    c.eqI(r.rtype, 0, "get 按业务键只返回普通轮（rtype=0）");
    c.eqStr(r.content, "NORMAL_BODY", "get 返回的是普通轮那行");
    c.report();
}
int main() {
    fs::path tmp = fs::temp_directory_path() / "memoc_round_key_space_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    std::string root = tmp.string();
    std::string e;
    if (!st.open(root, &e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    pid = st.projects().ensureProject(1, "/tmp/round_key_space", "rk", &err);
    if (pid <= 0) { std::printf("FAIL ensureProject: %s\n", err.c_str()); return 1; }
    fs::create_directories(root + "/1/" + std::to_string(pid));

    // 走项目库完整 DDL 建表(round_no 列在 DDL 里)
    {
        auto& db = agent::storage::db::DbManager::instance().project(pid);
        if (!db.execMulti(agent::storage::model::schema::kProjectDdl, &err)) {
            std::printf("FAIL kProjectDdl: %s\n", err.c_str());
            return 1;
        }
    }
    auto& rd = st.rounds(pid);

    test_t1_two_sessions(rd);
    test_t2_rowid_vs_roundno(rd);
    test_t3_ensure_idempotent(rd);
    test_t4_toolcalls_section(rd);
    test_t5_subid_isolation(rd);
    test_t6_get_markend(rd);
    test_t7_listby_conv_filter(rd);
    test_t8_conv_round_mapping(rd);
    test_t9_old_db_migrate(st, root);
    test_t10_count_by_conv(rd);
    test_t11_count_by_message(rd);
    test_t12_conv_vs_message_scope(rd);
    test_t13_compress_row_coexist(rd);
    test_t14_normal_write_no_pollute(rd);
    test_t15_count_excludes_compress(rd);
    test_t16_history_no_compress(rd);
    test_t17_compress_idempotent(rd);
    test_t18_listby_includes_compress(rd);

    st.close();
    std::printf("== test_round_key_space: %d/%d PASS ==\n", g_total - g_fail, g_total);
    return g_fail;
}