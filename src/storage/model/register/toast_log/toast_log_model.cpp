// model/register/toast_log/toast_log_model.cpp —— ToastLogModel 实现
#include "toast_log/toast_log_model.h"

#include "storage/db/infra/infra.h"

namespace agent::storage::model {

using entity::ToastLogRow;

long long ToastLogModel::append(std::string_view source, std::string_view category,
                                std::string_view level, std::string_view message,
                                std::string_view extra, std::string* err) {
    auto& db = registryDb_();
    db::InsertSpec ins;
    ins.table = "toast_log";
    ins.columns = {"ts", "source", "category", "level", "message", "extra"};
    ins.rows.push_back({db::Param::n(db::infra::nowMs()),
                        db::Param::t(std::string(source)),
                        db::Param::t(std::string(category)),
                        db::Param::t(level.empty() ? std::string("info") : std::string(level)),
                        db::Param::t(std::string(message)),
                        db::Param::t(extra.empty() ? std::string("{}") : std::string(extra))});
    return db.insert(ins, err);
}

std::vector<ToastLogRow> ToastLogModel::listRecent(int limit, std::string* err) {
    auto& db = registryDb_();
    db::QueryCond cond;
    cond.table = "toast_log";
    cond.fields = "*";
    cond.orders.push_back({"id", false});
    if (limit > 0) cond.limit = limit;
    return ToastLogRow::fromRawRows(db.query(cond, err));
}

std::vector<ToastLogRow> ToastLogModel::listByCategory(std::string_view category, int limit,
                                                        std::string* err) {
    auto& db = registryDb_();
    db::QueryCond cond;
    cond.table = "toast_log";
    cond.fields = "*";
    if (!category.empty()) {
        cond.wheres.push_back({"category", db::WhereItem::Op::Eq,
                               {db::Param::t(std::string(category))}});
    }
    cond.orders.push_back({"id", false});
    if (limit > 0) cond.limit = limit;
    return ToastLogRow::fromRawRows(db.query(cond, err));
}

long long ToastLogModel::count(std::string* err) {
    auto& db = registryDb_();
    return db.count({"toast_log", {}}, err);
}

long long ToastLogModel::trim(int keep, std::string* err) {
    if (keep <= 0) return count(err);
    auto& db = registryDb_();
    const std::string sql = "DELETE FROM toast_log WHERE id <= "
                            "(SELECT id FROM toast_log ORDER BY id DESC LIMIT 1 OFFSET ?)";
    db.execute(sql, {db::Param::n(keep)}, err);
    return count(err);
}

}  // namespace agent::storage::model
