// storage/db/infra/stmt.h —— 预编译语句 RAII：业务代码不许裸拼 SQL 字符串
// 绑定 1-based；step() 返回 true=有行、false=完成（err 为空）或失败。
#pragma once

#include <string>
#include <string_view>

#include <sqlite3.h>

namespace agent::storage::db::infra {

class Stmt {
public:
    Stmt() = default;
    ~Stmt() { reset(); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    bool prepare(sqlite3* db, const char* sql, std::string* err);
    bool bindText(int idx, const std::string& v);
    bool bindText(int idx, std::string_view v);
    bool bindInt64(int idx, long long v);
    bool bindDouble(int idx, double v);
    bool bindNull(int idx);

    bool step(std::string* err);
    bool stepDone(std::string* err);
    void reset();

    std::string colText(int i) const;
    long long   colInt64(int i) const;
    double      colDouble(int i) const;
    int         colInt(int i) const;
    bool        colIsNull(int i) const;
    sqlite3_stmt* raw() const { return st_; }

private:
    sqlite3_stmt* st_ = nullptr;
};

}  // namespace agent::storage::db::infra