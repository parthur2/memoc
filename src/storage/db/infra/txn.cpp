// storage/db/infra/txn.cpp —— 事务 RAII 实现
#include "storage/db/infra/txn.h"

#include "storage/db/infra/exec.h"

namespace agent::storage::db::infra {

bool ImmediateTxn::begin(std::string* err) {
    if (!db_) { if (err) *err = "txn: null db"; return false; }
    if (!execSql(db_, "BEGIN IMMEDIATE;", err)) return false;
    active_ = true;
    return true;
}

bool ImmediateTxn::commit(std::string* err) {
    if (!active_) return true;
    if (!execSql(db_, "COMMIT;", err)) return false;
    active_ = false;
    return true;
}

void ImmediateTxn::rollback() {
    if (!active_) return;
    std::string ignored;
    execSql(db_, "ROLLBACK;", &ignored);
    active_ = false;
}

}  // namespace agent::storage::db::infra