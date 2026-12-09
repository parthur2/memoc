// storage/db/infra/stmt.cpp —— 预编译语句 RAII 实现
#include "storage/db/infra/stmt.h"

#include "storage/db/infra/infra.h"

namespace agent::storage::db::infra {

bool Stmt::prepare(sqlite3* db, const char* sql, std::string* err) {
    reset();
    int rc = sqlite3_prepare_v2(db, sql, -1, &st_, nullptr);
    if (rc != SQLITE_OK) {
        if (err) *err = errOf(db, sql);
        st_ = nullptr;
        return false;
    }
    return true;
}

bool Stmt::bindText(int idx, const std::string& v) {
    return st_ && sqlite3_bind_text(st_, idx, v.c_str(), (int)v.size(), SQLITE_TRANSIENT) == SQLITE_OK;
}

bool Stmt::bindText(int idx, std::string_view v) {
    // 空 string_view 可能 data()==nullptr —— sqlite3_bind_text 对 NULL 文本指针
    // 绑定为 SQL NULL 而非 ''，会触发 NOT NULL 列约束失败。统一兜底绑空串。
    static const char kEmpty = '\0';
    const char* p = v.data() ? v.data() : &kEmpty;
    return st_ && sqlite3_bind_text(st_, idx, p, (int)v.size(), SQLITE_TRANSIENT) == SQLITE_OK;
}

bool Stmt::bindInt64(int idx, long long v) {
    return st_ && sqlite3_bind_int64(st_, idx, v) == SQLITE_OK;
}

bool Stmt::bindDouble(int idx, double v) {
    return st_ && sqlite3_bind_double(st_, idx, v) == SQLITE_OK;
}

bool Stmt::bindNull(int idx) {
    return st_ && sqlite3_bind_null(st_, idx) == SQLITE_OK;
}

bool Stmt::step(std::string* err) {
    if (!st_) { if (err) *err = "step: no statement"; return false; }
    int rc = sqlite3_step(st_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    if (err) *err = sqlite3_errmsg(sqlite3_db_handle(st_));
    return false;
}

bool Stmt::stepDone(std::string* err) {
    if (!st_) { if (err) *err = "stepDone: no statement"; return false; }
    int rc = sqlite3_step(st_);
    if (rc == SQLITE_DONE) return true;
    if (err) *err = sqlite3_errmsg(sqlite3_db_handle(st_));
    return false;
}

void Stmt::reset() {
    if (st_) { sqlite3_finalize(st_); st_ = nullptr; }
}

std::string Stmt::colText(int i) const {
    const unsigned char* p = st_ ? sqlite3_column_text(st_, i) : nullptr;
    if (!p) return {};
    int n = sqlite3_column_bytes(st_, i);
    return std::string(reinterpret_cast<const char*>(p), (size_t)(n < 0 ? 0 : n));
}

long long Stmt::colInt64(int i) const { return st_ ? sqlite3_column_int64(st_, i) : 0; }
double    Stmt::colDouble(int i) const { return st_ ? sqlite3_column_double(st_, i) : 0.0; }
int       Stmt::colInt(int i) const   { return st_ ? sqlite3_column_int(st_, i) : 0; }
bool      Stmt::colIsNull(int i) const { return !st_ || sqlite3_column_type(st_, i) == SQLITE_NULL; }

}  // namespace agent::storage::db::infra