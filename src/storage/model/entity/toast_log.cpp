// model/entity/toast_log.cpp —— ToastLogRow 转换实现
#include "storage/model/entity/toast_log.h"

#include <cstdlib>

namespace agent::storage::model::entity {

ToastLogRow ToastLogRow::fromRawRow(const db::RawRow& r) {
    ToastLogRow t;
    t.id = std::atoll(r.get("id").c_str());
    t.ts = std::atoll(r.get("ts").c_str());
    t.source = r.get("source");
    t.category = r.get("category");
    t.level = r.get("level");
    t.message = r.get("message");
    t.extra = r.get("extra");
    return t;
}

std::vector<ToastLogRow> ToastLogRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<ToastLogRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity
