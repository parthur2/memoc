// storage/db/db_transaction.cpp —— 写事务实现：write / withTxn / maintain
// write = 单语句 BEGIN IMMEDIATE 自动事务；withTxn = 跨表手动事务；maintain = DDL/迁移专用。
#include "storage/db/db.h"

#include "storage/db/batch/batch_writer.h"
#include "storage/db/infra/infra.h"
#include "storage/db/infra/stmt.h"
#include "storage/db/infra/txn.h"

namespace agent::storage::db {

bool Db::write(std::function<bool(Writer&)> fn, std::string* err) {
    std::lock_guard<std::mutex> lk(wmtx_);
    if (!wdb_) { if (err) *err = "write: conn null"; return false; }
    infra::ImmediateTxn txn(wdb_);
    if (!txn.begin(err)) return false;
    Writer w(wdb_);
    if (!fn(w)) { txn.rollback(); return false; }
    if (!txn.commit(err)) return false;
    return true;
}

bool Db::withTxn(std::function<bool(sqlite3*)> fn, std::string* err) {
    std::lock_guard<std::mutex> lk(wmtx_);
    if (!wdb_) { if (err) *err = "withTxn: conn null"; return false; }
    infra::ImmediateTxn txn(wdb_);
    if (!txn.begin(err)) return false;
    if (!fn(wdb_)) { txn.rollback(); return false; }
    if (!txn.commit(err)) return false;
    return true;
}

bool Db::maintain(std::function<bool(sqlite3*)> fn, std::string* err) {
    std::lock_guard<std::mutex> lk(wmtx_);
    if (!wdb_) { if (err) *err = "maintain: conn null"; return false; }
    // maintain 不包事务，回调自管（DDL 自带事务；vacuum 用 autocommit PRAGMA）。
    return fn(wdb_);
}

void Db::enqueue(SqlOp op) {
    if (bw_) bw_->enqueue(std::move(op));
}

bool Db::flush(int timeout_ms) {
    return bw_ ? bw_->flush(timeout_ms) : true;
}

}  // namespace agent::storage::db