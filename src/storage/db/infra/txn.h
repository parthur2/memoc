// storage/db/infra/txn.h —— BEGIN IMMEDIATE 事务 RAII：析构自动 rollback
// 事务一律 IMMEDIATE 拿写锁；用完必须 commit()/rollback() 显式结束。
#pragma once

#include <string>

#include <sqlite3.h>

namespace agent::storage::db::infra {

class ImmediateTxn {
public:
    explicit ImmediateTxn(sqlite3* db) : db_(db) {}
    ~ImmediateTxn() { if (active_) rollback(); }
    ImmediateTxn(const ImmediateTxn&) = delete;
    ImmediateTxn& operator=(const ImmediateTxn&) = delete;

    bool begin(std::string* err);
    bool commit(std::string* err);
    void rollback();
    bool active() const { return active_; }

private:
    sqlite3* db_ = nullptr;
    bool     active_ = false;
};

}  // namespace agent::storage::db::infra