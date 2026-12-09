// storage/db/db_query.cpp —— 查询类方法实现：query / first / getScalar / getColumn / count
// 支持裸 SQL + Param，也支持 QueryCond（db 自己拼 SQL）。
#include "storage/db/db.h"

#include <sstream>

#include "storage/db/infra/stmt.h"
#include "storage/db/infra/txn.h"

namespace agent::storage::db {

namespace {

// 单条 SQL + Param → RawRow 列表（用读池）。
std::vector<RawRow> runQuery(sqlite3* db, const std::string& sql,
                             const std::vector<Param>& params, std::string* err) {
    std::vector<RawRow> rows;
    infra::Stmt st;
    if (!st.prepare(db, sql.c_str(), err)) return rows;
    for (size_t i = 0; i < params.size(); ++i) {
        const Param& p = params[i];
        int idx = (int)i + 1;
        bool ok;
        if (p.is_text) ok = st.bindText(idx, p.text);
        else if (p.is_real) ok = st.bindDouble(idx, p.real);
        else ok = st.bindInt64(idx, p.num);
        if (!ok) { if (err) *err = "bind failed"; return rows; }
    }
    while (true) {
        std::string eerr;
        if (!st.step(&eerr)) {
            if (!eerr.empty()) { if (err) *err = eerr; return {}; }
            break;
        }
        RawRow r;
        int n = sqlite3_column_count(st.raw());
        for (int i = 0; i < n; ++i) {
            r.names.push_back(sqlite3_column_name(st.raw(), i));
            const unsigned char* p = sqlite3_column_text(st.raw(), i);
            int sz = sqlite3_column_bytes(st.raw(), i);
            r.values.emplace_back(p ? std::string(reinterpret_cast<const char*>(p), sz) : std::string());
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

// 单条 SQL → 第一行（用读池）。
std::optional<RawRow> runFirst(sqlite3* db, const std::string& sql,
                                const std::vector<Param>& params, std::string* err) {
    infra::Stmt st;
    if (!st.prepare(db, sql.c_str(), err)) return std::nullopt;
    for (size_t i = 0; i < params.size(); ++i) {
        const Param& p = params[i];
        int idx = (int)i + 1;
        bool ok;
        if (p.is_text) ok = st.bindText(idx, p.text);
        else if (p.is_real) ok = st.bindDouble(idx, p.real);
        else ok = st.bindInt64(idx, p.num);
        if (!ok) { if (err) *err = "bind failed"; return std::nullopt; }
    }
    std::string eerr;
    if (!st.step(&eerr)) {
        if (!eerr.empty()) { if (err) *err = eerr; return std::nullopt; }
        return std::nullopt;
    }
    RawRow r;
    int n = sqlite3_column_count(st.raw());
    for (int i = 0; i < n; ++i) {
        r.names.push_back(sqlite3_column_name(st.raw(), i));
        const unsigned char* p = sqlite3_column_text(st.raw(), i);
        int sz = sqlite3_column_bytes(st.raw(), i);
        r.values.emplace_back(p ? std::string(reinterpret_cast<const char*>(p), sz) : std::string());
    }
    return r;
}

// SQL 构建：WHERE 子句。
void appendWhereSql(std::ostringstream& os, const std::vector<WhereItem>& wheres,
                    std::vector<Param>& params, bool& first) {
    for (const auto& w : wheres) {
        os << (first ? " WHERE " : " AND ");
        first = false;
        const char* op = "=";
        switch (w.op) {
            case WhereItem::Op::Eq: op = "="; break;
            case WhereItem::Op::Ne: op = "!="; break;
            case WhereItem::Op::Lt: op = "<"; break;
            case WhereItem::Op::Le: op = "<="; break;
            case WhereItem::Op::Gt: op = ">"; break;
            case WhereItem::Op::Ge: op = ">="; break;
            case WhereItem::Op::In: os << w.field << " IN ("; break;
            case WhereItem::Op::NotIn: os << w.field << " NOT IN ("; break;
            case WhereItem::Op::Like: op = "LIKE"; break;
            case WhereItem::Op::NotLike: op = "NOT LIKE"; break;
            case WhereItem::Op::IsNull: os << w.field << " IS NULL"; continue;
            case WhereItem::Op::IsNotNull: os << w.field << " IS NOT NULL"; continue;
        }
        if (w.op == WhereItem::Op::In || w.op == WhereItem::Op::NotIn) {
            for (size_t i = 0; i < w.values.size(); ++i) {
                if (i) os << ",";
                os << "?";
                params.push_back(w.values[i]);
            }
            os << ")";
        } else {
            os << w.field << " " << op << " ?";
            if (!w.values.empty()) params.push_back(w.values[0]);
        }
    }
}

// SQL 构建：JOIN 子句。
void appendJoinSql(std::ostringstream& os, const std::vector<JoinItem>& joins) {
    for (const auto& j : joins) {
        os << " " << j.type << " JOIN " << j.table;
        if (!j.alias.empty()) os << " AS " << j.alias;
        os << " ON";
        bool first = true;
        for (const auto& kv : j.on) {
            os << (first ? " " : " AND ") << kv.first << "=" << kv.second;
            first = false;
        }
    }
}

void appendOrderGroup(std::ostringstream& os, const QueryCond& cond) {
    if (!cond.group_by.empty()) os << " GROUP BY " << cond.group_by;
    if (!cond.having.empty()) os << " HAVING " << cond.having;
    if (!cond.orders.empty()) {
        os << " ORDER BY ";
        bool first = true;
        for (const auto& o : cond.orders) {
            os << (first ? "" : ", ") << o.field << (o.asc ? " ASC" : " DESC");
            first = false;
        }
    }
    if (cond.limit > 0) os << " LIMIT " << cond.limit;
    if (cond.offset > 0) os << " OFFSET " << cond.offset;
}

}  // namespace

std::pair<std::string, std::vector<Param>> Db::buildSqlFromCond_(const QueryCond& cond) const {
    std::ostringstream os;
    std::vector<Param> params;
    os << "SELECT " << cond.fields << " FROM " << cond.table;
    if (!cond.alias.empty()) os << " AS " << cond.alias;
    appendJoinSql(os, cond.joins);
    bool first = true;
    appendWhereSql(os, cond.wheres, params, first);
    appendOrderGroup(os, cond);
    return {os.str(), std::move(params)};
}

// ---- 裸 SQL 查询 ----
std::vector<RawRow> Db::query(const std::string& sql,
                              const std::vector<Param>& params, std::string* err) {
    auto r = lease();
    if (!r.raw()) { if (err) *err = "query: no reader"; return {}; }
    return runQuery(r.raw(), sql, params, err);
}

std::optional<RawRow> Db::first(const std::string& sql,
                                const std::vector<Param>& params, std::string* err) {
    auto r = lease();
    if (!r.raw()) { if (err) *err = "first: no reader"; return std::nullopt; }
    return runFirst(r.raw(), sql, params, err);
}

std::string Db::getScalar(const std::string& field, const std::string& sql,
                          const std::vector<Param>& params, std::string* err) {
    auto r = lease();
    if (!r.raw()) { if (err) *err = "getScalar: no reader"; return {}; }
    auto opt = runFirst(r.raw(), sql, params, err);
    if (!opt) return {};
    return opt->get(field);
}

std::vector<std::string> Db::getColumn(const std::string& field, const std::string& sql,
                                       const std::vector<Param>& params, std::string* err) {
    std::vector<std::string> out;
    auto rows = query(sql, params, err);
    out.reserve(rows.size());
    for (auto& r : rows) out.push_back(r.get(field));
    return out;
}

// ---- QueryCond 查询 ----
std::vector<RawRow> Db::query(const QueryCond& cond, std::string* err) {
    auto [sql, params] = buildSqlFromCond_(cond);
    return query(sql, params, err);
}

std::optional<RawRow> Db::first(const QueryCond& cond, std::string* err) {
    auto [sql, params] = buildSqlFromCond_(cond);
    return first(sql, params, err);
}

long long Db::count(const QueryCond& cond, std::string* err) {
    std::ostringstream os;
    std::vector<Param> params;
    os << "SELECT count(*) AS cnt FROM " << cond.table;
    if (!cond.alias.empty()) os << " AS " << cond.alias;
    appendJoinSql(os, cond.joins);
    bool first = true;
    appendWhereSql(os, cond.wheres, params, first);
    auto rows = query(os.str(), params, err);
    if (rows.empty()) return 0;
    try { return std::stoll(rows[0].get("cnt")); } catch (...) { return 0; }
}

}  // namespace agent::storage::db