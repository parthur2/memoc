// model/register/meta/meta_model.cpp —— MetaModel 实现
#include "meta/meta_model.h"

#include "storage/db/db_types.h"

namespace agent::storage::model {

bool MetaModel::get(std::string_view key, std::string* out, std::string* err) {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "meta";
    cond.fields = "v";
    cond.wheres.push_back({"k", db::WhereItem::Op::Eq, {db::Param::t(std::string(key))}});
    cond.limit = 1;
    auto rows = db.query(cond, err);
    if (rows.empty()) return false;
    if (out) *out = rows[0].get("v");
    return true;
}

bool MetaModel::set(std::string_view key, std::string_view value, std::string* err) {
    auto& db = mgr_.registry();
    std::string sql = "INSERT INTO meta(k, v) VALUES(?1, ?2) "
                      "ON CONFLICT(k) DO UPDATE SET v=?2";
    return db.execute(sql, {db::Param::t(std::string(key)),
                            db::Param::t(std::string(value))}, err) >= 0;
}

std::vector<std::pair<std::string, std::string>> MetaModel::all() {
    auto& db = mgr_.registry();
    db::QueryCond cond;
    cond.table = "meta";
    cond.fields = "k, v";
    auto rows = db.query(cond);
    std::vector<std::pair<std::string, std::string>> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        out.emplace_back(r.get("k"), r.get("v"));
    }
    return out;
}

}  // namespace agent::storage::model
