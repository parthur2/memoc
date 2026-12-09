// storage/db/infra/exec.cpp —— 无结果 SQL 快捷执行实现
#include "storage/db/infra/exec.h"

#include <chrono>
#include <thread>

#include "storage/db/infra/infra.h"

namespace agent::storage::db::infra {

namespace {
constexpr int kBackoffMs[] = {50, 150, 400};
}

bool execSql(sqlite3* db, const std::string& sql, std::string* err) {
    if (!db) { if (err) *err = "execSql: null db"; return false; }
    char* e = nullptr;
    int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &e);
    if (rc != SQLITE_OK) {
        if (err) *err = e ? e : errOf(db, "exec");
        if (e) sqlite3_free(e);
        return false;
    }
    if (e) sqlite3_free(e);
    return true;
}

int execWithRetry(sqlite3* db, const char* sql, std::string* err) {
    if (!db) { if (err) *err = "execWithRetry: null db"; return SQLITE_MISUSE; }
    for (int attempt = 0; ; ++attempt) {
        std::string local;
        if (execSql(db, sql, &local)) return SQLITE_OK;
        int rc = sqlite3_extended_errcode(db);
        bool busy = (rc & 0xFF) == SQLITE_BUSY || (rc & 0xFF) == SQLITE_LOCKED;
        if (!busy || attempt >= (int)(sizeof(kBackoffMs) / sizeof(kBackoffMs[0]))) {
            if (err) *err = local;
            return rc & 0xFF;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kBackoffMs[attempt]));
    }
}

}  // namespace agent::storage::db::infra