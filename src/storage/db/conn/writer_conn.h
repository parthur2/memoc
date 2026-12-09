// storage/db/conn/writer_conn.h —— 写事务回调入参 Writer（Db::write(fn) 拿到）
// stmt() 是一块可反复 prepare 的语句草稿；raw() 取 last_insert_rowid 等 C API 值。
#pragma once

#include <sqlite3.h>

#include "storage/db/infra/stmt.h"

namespace agent::storage::db {

class Db;
using ::sqlite3;

class Writer {
public:
    sqlite3* raw() const { return raw_; }
    infra::Stmt& stmt() { return st_; }

private:
    friend class Db;
    explicit Writer(sqlite3* raw) : raw_(raw) {}
    sqlite3*   raw_ = nullptr;
    infra::Stmt st_;
};

}  // namespace agent::storage::db