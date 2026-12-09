// storage/db/infra/exec.h —— 无结果 SQL 快捷执行 + 退避重试
// execSql：一次执行（可含多条语句）；execWithRetry：遇 SQLITE_BUSY 退避重试 3 次。
#pragma once

#include <string>

#include <sqlite3.h>

namespace agent::storage::db::infra {

// 执行任意 SQL（含多条语句），不做重试。失败返回 false 并填 err。
bool execSql(sqlite3* db, const std::string& sql, std::string* err);

// 执行单条 SQL，遇 SQLITE_BUSY/SQLITE_LOCKED 按 [50,150,400] ms 退避重试 3 次。
// 返回最后一次 sqlite 错误码；*err 失败时填原因。成功返回 SQLITE_OK。
int execWithRetry(sqlite3* db, const char* sql, std::string* err);

}  // namespace agent::storage::db::infra