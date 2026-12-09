// product/register/toast_log/toast_log_store.cpp —— ToastLogStore 实现
#include "toast_log/toast_log_store.h"

#include "storage/model/schema/registry_schema.h"

namespace agent::storage::product {

long long ToastLogStore::append(std::string_view source, std::string_view category,
                                std::string_view level, std::string_view message,
                                std::string_view extra, std::string* err) {
    const long long id = model_.append(source, category, level, message, extra, err);
    if (id <= 0) return id;
    std::string e;
    trimToLimit(&e);
    return id;
}

std::vector<model::entity::ToastLogRow> ToastLogStore::listRecent(int limit, std::string* err) {
    return model_.listRecent(limit, err);
}

std::vector<model::entity::ToastLogRow> ToastLogStore::listByCategory(std::string_view category,
                                                                       int limit,
                                                                       std::string* err) {
    return model_.listByCategory(category, limit, err);
}

long long ToastLogStore::count(std::string* err) {
    return model_.count(err);
}

long long ToastLogStore::trim(int keep, std::string* err) {
    return model_.trim(keep, err);
}

int ToastLogStore::maxRows(std::string* err) {
    const int v = cfg_.getInt(model::entity::CfgTable::Base, "ui.toast_log", "max_rows",
                              model::schema::kToastLogMaxRows, nullptr, nullptr);
    if (v <= 0) {
        if (err) *err = "ui.toast_log.max_rows 非法（<=0）⇒ 用默认上限";
        return model::schema::kToastLogMaxRows;
    }
    return v;
}

long long ToastLogStore::trimToLimit(std::string* err) {
    const int keep = maxRows(err);
    const long long n = model_.count(err);
    if (n <= keep) return n;
    return model_.trim(keep, err);
}

}  // namespace agent::storage::product
