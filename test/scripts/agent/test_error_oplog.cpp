// test_error_oplog.cpp —— **所有 agent 错误入 oplogs**闸门（用户 2026-11-01 要求）。
// 锁住：①原因分类（超时/4xx/5xx/网络/配置/错误）；②error 级 oplogs 行真的落库，
// 内容带「原因=」+「中断=是/否」+ 模块 + 原文；③定位 ID 落在表列；④空文本 ⇒ 不写。
#include <cstdio>
#include <filesystem>
#include <string>

#include <sqlite3.h>

#include "infra/entity/context.h"
#include "infra/llm/llm_manager.h"
#include "product/support/error_oplog.h"
#include "storage/db/db_manager.h"
#include "storage/model/schema/project_schema.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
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

// 查 error 级 oplogs 里 content 含指定片段的行数。
static long long countOpLog(sqlite3* db, const std::string& like) {
    sqlite3_stmt* st = nullptr;
    const std::string sql = "SELECT COUNT(*) FROM oplogs WHERE logtype='error' AND content LIKE '%" +
                            like + "%'";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return -1;
    }
    long long r = -1;
    if (sqlite3_step(st) == SQLITE_ROW) r = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return r;
}

// 查 error 级 oplogs 里首条 content 含指定片段的行内容。
static std::string opLogContent(sqlite3* db, const std::string& like) {
    sqlite3_stmt* st = nullptr;
    const std::string sql = "SELECT content FROM oplogs WHERE logtype='error' AND content LIKE '%" +
                            like + "%' LIMIT 1";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) {
        if (st) sqlite3_finalize(st);
        return "<prepare-fail>";
    }
    std::string r;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char* t = sqlite3_column_text(st, 0);
        if (t) r = reinterpret_cast<const char*>(t);
    }
    sqlite3_finalize(st);
    return r;
}

// ---- T1：错误原因分类 ----
static void testT1Classify() {
    Checker c{"T1 错误原因分类", true, {}};
    const auto cls = [](const std::string& s) { return agent::infra::LlmManager::classifyErrorCause(s); };
    c.req(cls("HTTP 401: unauthorized") == "4xx", "4xx", cls("HTTP 401: unauthorized"));
    c.req(cls("HTTP 404: not found") == "4xx", "4xx", cls("HTTP 404: not found"));
    c.req(cls("HTTP 429: too many requests") == "4xx", "4xx", cls("HTTP 429: too many requests"));
    c.req(cls("HTTP 500: internal server error") == "5xx", "5xx", cls("HTTP 500: internal server error"));
    c.req(cls("HTTP 503: service unavailable") == "5xx", "5xx", cls("HTTP 503: service unavailable"));
    // 状态码优先于关键词："HTTP 504: gateway timeout" 是 5xx 不是超时。
    c.req(cls("HTTP 504: gateway timeout") == "5xx", "5xx", cls("HTTP 504: gateway timeout"));
    c.req(cls("LLM 单轮生成超时（超过 1200 秒仍未结束）") == "超时", "超时",
          cls("LLM 单轮生成超时（超过 1200 秒仍未结束）"));
    c.req(cls("无响应 / 连接被关闭") == "网络", "网络", cls("无响应 / 连接被关闭"));
    c.req(cls("LLM 本地配置错误[no_model] 没有可用的模型") == "配置", "配置",
          cls("LLM 本地配置错误[no_model] 没有可用的模型"));
    // 流内服务端错误（HTTP 200 + SSE 错误段）没有状态码 ⇒ 靠语义判 4xx/5xx。
    c.req(cls("LLM 服务端返回错误（model=m）：invalid api key") == "4xx", "4xx",
          cls("LLM 服务端返回错误（model=m）：invalid api key"));
    c.req(cls("LLM 服务端临时故障（model=m）：Upstream Response Error") == "5xx", "5xx",
          cls("LLM 服务端临时故障（model=m）：Upstream Response Error"));
    c.req(cls("某个说不清的错误") == "错误", "错误", cls("某个说不清的错误"));
    c.report();
}

// 造测试库：建项目 + 建目录 + 跑 DDL + 加载路由 yaml。返回 project.db 句柄。
static sqlite3* setupProjectDb(long long* pid_out, std::string* err) {
    const std::string root = "test/scripts/agent/_run/error_oplog";
    std::error_code ec;
    fs::remove_all(root, ec);
    auto& st = agent::storage::Storage::instance();
    if (!st.open(root, err)) return nullptr;
    const long long pid = st.projects().ensureProject(1, "/tmp/error_oplog_test", "error_oplog_test", err);
    if (pid <= 0) return nullptr;
    fs::create_directories(root + "/1/" + std::to_string(pid), ec);
    sqlite3* raw = nullptr;
    const std::string dbpath = root + "/1/" + std::to_string(pid) + "/project.db";
    sqlite3_open(dbpath.c_str(), &raw);
    if (!raw) return nullptr;
    char* errm = nullptr;
    if (sqlite3_exec(raw, agent::storage::model::schema::kProjectDdl, nullptr, nullptr, &errm) != SQLITE_OK) {
        if (errm) { *err = errm; sqlite3_free(errm); }
        sqlite3_close(raw);
        return nullptr;
    }
    auto& sink = agent::storage::product::bridge::StorageEventSink::instance();
    if (!sink.loadFromFile(MEMOC_EVENT_YAML, err)) {
        sqlite3_close(raw);
        return nullptr;
    }
    *pid_out = pid;
    return raw;
}

// 写四条错误：5xx 重试（未中断）/ guard 中断 / 僵尸回收 / 空文本（不写）。
static void writeSampleErrors(long long pid) {
    agent::infra::AgentContext ctx;
    ctx.project_id = pid;
    ctx.conversation_id = 7;
    ctx.message_id = 13;
    ctx.round_id = 2;
    agent::product::support::logError(ctx, "llm.retry",
                                      "[LLM 调用失败] 第 1/4 次尝试失败：HTTP 503: service unavailable",
                                      false);
    agent::product::support::logError(ctx, "round.guard",
                                      "[guard 中断] round=2 检测到工具连续循环", true);
    agent::product::support::logErrorById(pid, 7, 13, 0, "session_status_watch.zombie",
                                           "子 Agent 僵尸行：进程重启前遗留的运行中状态", true);
    agent::product::support::logError(ctx, "llm.retry", "", true);
}

// 断言：三条 error 行都在，内容带分类/中断/模块/原文，定位 ID 落在表列。
static void assertOpLogRows(sqlite3* raw) {
    Checker c{"T2 error 级 oplogs 落库（原因分类 + 中断标记）", true, {}};
    c.eqI(countOpLog(raw, "HTTP 503"), 1, "5xx 重试错误行数");
    c.eqI(countOpLog(raw, "guard 中断"), 1, "guard 中断错误行数");
    c.eqI(countOpLog(raw, "僵尸行"), 1, "僵尸回收错误行数");
    c.eqI(countOpLog(raw, ""), 3, "error 行总数（空文本不写）");
    const std::string retry_line = opLogContent(raw, "HTTP 503");
    c.req(retry_line.find("原因=5xx") != std::string::npos, "含 原因=5xx", retry_line);
    c.req(retry_line.find("中断=否") != std::string::npos, "含 中断=否", retry_line);
    c.req(retry_line.find("[llm.retry]") != std::string::npos, "含模块名", retry_line);
    c.req(retry_line.find("HTTP 503") != std::string::npos, "含错误原文", retry_line);
    const std::string guard_line = opLogContent(raw, "guard 中断");
    c.req(guard_line.find("中断=是") != std::string::npos, "含 中断=是", guard_line);
    c.req(guard_line.find("[round.guard]") != std::string::npos, "含模块名", guard_line);
    sqlite3_stmt* st = nullptr;
    long long got_msg = -1;
    long long got_round = -1;
    if (sqlite3_prepare_v2(raw, "SELECT msg_id, roundid FROM oplogs WHERE content LIKE '%guard 中断%'",
                            -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            got_msg = sqlite3_column_int64(st, 0);
            got_round = sqlite3_column_int64(st, 1);
        }
    }
    if (st) sqlite3_finalize(st);
    c.eqI(got_msg, 13, "oplogs.msg_id");
    c.eqI(got_round, 2, "oplogs.roundid");
    c.report();
}

// ---- T2：error 级 oplogs 落库 ----
static void testT2Write() {
    Checker c{"T2 准备测试库", true, {}};
    long long pid = 0;
    std::string err;
    sqlite3* raw = setupProjectDb(&pid, &err);
    if (!raw) {
        c.req(false, "准备测试库成功", err);
        c.report();
        return;
    }
    c.report();
    writeSampleErrors(pid);
    assertOpLogRows(raw);
    sqlite3_close(raw);
}

int main() {
    std::printf("== test_error_oplog (所有 agent 错误入 oplogs) ==\n");
    testT1Classify();
    testT2Write();
    std::printf("\n== error_oplog: %d failure(s) / %d case(s) ==\n", g_fail, g_total);
    return g_fail == 0 ? 0 : 1;
}
