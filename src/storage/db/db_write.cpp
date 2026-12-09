// storage/db/db_write.cpp —— 写方法实现：execute(SQL) / lastInsertId / InsertSpec / UpdateSpec / DeleteSpec
// 写连接由 Db::wmutex 串行保护，单线程写。
#include "storage/db/db.h"

#include <cstdio>
#include <cstring>
#include <sstream>

#include "storage/db/infra/exec.h"
#include "storage/db/infra/stmt.h"

namespace agent::storage::db {

namespace {

// 把 Param 列表展开成 SQL 片段（生成 ? 占位符）。
std::string placeholders(size_t n) {
    std::string s;
    for (size_t i = 0; i < n; ++i) { if (i) s += ","; s += "?"; }
    return s;
}

// 用 Stmt 绑定 Param 数组。
bool bindParams(infra::Stmt& st, const std::vector<Param>& params) {
    for (size_t i = 0; i < params.size(); ++i) {
        int idx = (int)i + 1;
        const Param& p = params[i];
        bool ok;
        if (p.is_text) ok = st.bindText(idx, p.text);
        else if (p.is_real) ok = st.bindDouble(idx, p.real);
        else ok = st.bindInt64(idx, p.num);
        if (!ok) return false;
    }
    return true;
}

// 单条 SQL 执行 + 返回受影响行数。
int execChanges(sqlite3* db, const std::string& sql,
                 const std::vector<Param>& params, std::string* err) {
    infra::Stmt st;
    if (!st.prepare(db, sql.c_str(), err)) return -1;
    if (!bindParams(st, params)) { if (err) *err = "bind failed"; return -1; }
    std::string eerr;
    if (!st.stepDone(&eerr)) { if (err) *err = eerr; return -1; }
    return sqlite3_changes(db);
}

// 构造 INSERT SQL。
std::pair<std::string, std::vector<Param>> buildInsert(const InsertSpec& spec) {
    std::ostringstream os;
    os << "INSERT INTO " << spec.table << " (";
    for (size_t i = 0; i < spec.columns.size(); ++i) {
        if (i) os << ",";
        os << spec.columns[i];
    }
    os << ") VALUES ";
    std::vector<Param> all;
    for (size_t r = 0; r < spec.rows.size(); ++r) {
        if (r) os << ",";
        os << "(" << placeholders(spec.rows[r].size()) << ")";
        for (auto& p : spec.rows[r]) all.push_back(std::move(const_cast<Param&>(p)));
    }
    return {os.str(), std::move(all)};
}

}  // namespace

int Db::execute(const std::string& sql, const std::vector<Param>& params, std::string* err) {
    std::lock_guard<std::mutex> lk(wmtx_);
    if (!wdb_) { if (err) *err = "execute: write conn null"; return -1; }
    return execChanges(wdb_, sql, params, err);
}

long long Db::lastInsertId() {
    std::lock_guard<std::mutex> lk(wmtx_);
    return wdb_ ? sqlite3_last_insert_rowid(wdb_) : 0;
}

long long Db::insert(const InsertSpec& spec, std::string* err) {
    std::lock_guard<std::mutex> lk(wmutex());
    if (!wdb_) { if (err) *err = "insert: write conn null"; return 0; }
    // vendor sqlite3 amalgamation 硬编码 SQLITE_MAX_VARIABLE_NUMBER=32766；
    // 单次 INSERT 超过则自动分批（每批最多 30000 个变量）。
    constexpr size_t kBatchMaxVars = 30000;
    const size_t cols = spec.columns.size();
    const size_t per_row = cols > 0 ? cols : 1;
    const size_t max_rows = spec.rows.empty() ? 1 : (kBatchMaxVars / per_row);
    if (max_rows == 0 || spec.rows.size() <= max_rows) {
        auto [sql, params] = buildInsert(spec);
        infra::Stmt st;
        if (!st.prepare(wdb_, sql.c_str(), err)) return 0;
        if (!bindParams(st, params)) { if (err) *err = "bind failed"; return 0; }
        std::string eerr;
        if (!st.stepDone(&eerr)) { if (err) *err = eerr; return 0; }
        return sqlite3_last_insert_rowid(wdb_);
    }
    long long last_id = 0;
    for (size_t off = 0; off < spec.rows.size(); off += max_rows) {
        InsertSpec sub;
        sub.table = spec.table;
        sub.columns = spec.columns;
        size_t end = std::min(off + max_rows, spec.rows.size());
        for (size_t i = off; i < end; ++i) sub.rows.push_back(spec.rows[i]);
        auto [sql, params] = buildInsert(sub);
        infra::Stmt st;
        if (!st.prepare(wdb_, sql.c_str(), err)) return 0;
        if (!bindParams(st, params)) { if (err) *err = "bind failed"; return 0; }
        std::string eerr;
        if (!st.stepDone(&eerr)) { if (err) *err = eerr; return 0; }
        last_id = sqlite3_last_insert_rowid(wdb_);
    }
    return last_id;
}

int Db::execute(const UpdateSpec& spec, std::string* err) {
    std::ostringstream os;
    os << "UPDATE " << spec.table << " SET ";
    std::vector<Param> params;
    for (size_t i = 0; i < spec.sets.size(); ++i) {
        if (i) os << ",";
        os << spec.sets[i].first << "=?";
        if (!spec.sets[i].second.empty()) params.push_back(spec.sets[i].second[0]);
    }
    bool first = true;
    for (const auto& w : spec.wheres) {
        os << (first ? " WHERE " : " AND ");
        first = false;
        const char* op = "=";
        bool special = false;
        switch (w.op) {
            case WhereItem::Op::Eq: op = "="; break;
            case WhereItem::Op::Ne: op = "!="; break;
            case WhereItem::Op::Lt: op = "<"; break;
            case WhereItem::Op::Le: op = "<="; break;
            case WhereItem::Op::Gt: op = ">"; break;
            case WhereItem::Op::Ge: op = ">="; break;
            case WhereItem::Op::Like: op = "LIKE"; break;
            case WhereItem::Op::NotLike: op = "NOT LIKE"; break;
            case WhereItem::Op::IsNull: os << w.field << " IS NULL"; special = true; break;
            case WhereItem::Op::IsNotNull: os << w.field << " IS NOT NULL"; special = true; break;
            default: break;
        }
        if (special) continue;
        os << w.field << " " << op << " ?";
        if (!w.values.empty()) params.push_back(w.values[0]);
    }
    std::lock_guard<std::mutex> lk(wmutex());
    if (!wdb_) { if (err) *err = "update: write conn null"; return -1; }
    return execChanges(wdb_, os.str(), params, err);
}

int Db::execute(const DeleteSpec& spec, std::string* err) {
    std::ostringstream os;
    os << "DELETE FROM " << spec.table;
    std::vector<Param> params;
    bool first = true;
    for (const auto& w : spec.wheres) {
        os << (first ? " WHERE " : " AND ");
        first = false;
        const char* op = "=";
        bool special = false;
        switch (w.op) {
            case WhereItem::Op::Eq: op = "="; break;
            case WhereItem::Op::Ne: op = "!="; break;
            case WhereItem::Op::Lt: op = "<"; break;
            case WhereItem::Op::Le: op = "<="; break;
            case WhereItem::Op::Gt: op = ">"; break;
            case WhereItem::Op::Ge: op = ">="; break;
            case WhereItem::Op::Like: op = "LIKE"; break;
            case WhereItem::Op::NotLike: op = "NOT LIKE"; break;
            case WhereItem::Op::IsNull: os << w.field << " IS NULL"; special = true; break;
            case WhereItem::Op::IsNotNull: os << w.field << " IS NOT NULL"; special = true; break;
            default: break;
        }
        if (special) continue;
        os << w.field << " " << op << " ?";
        if (!w.values.empty()) params.push_back(w.values[0]);
    }
    std::lock_guard<std::mutex> lk(wmutex());
    if (!wdb_) { if (err) *err = "delete: write conn null"; return -1; }
    return execChanges(wdb_, os.str(), params, err);
}

// 多语句 DDL（CREATE/INSERT 拼一串）。写连接串行保护。
bool Db::execMulti(const char* sql, std::string* err) {
    std::lock_guard<std::mutex> lk(wmutex());
    if (!wdb_) { if (err) *err = "execMulti: write conn null"; return false; }
    return infra::execSql(wdb_, sql, err);
}

}  // namespace agent::storage::db