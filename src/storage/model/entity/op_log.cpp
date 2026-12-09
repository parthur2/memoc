// model/entity/op_log.cpp —— OpLogRow 转换实现
#include "storage/model/entity/op_log.h"

#include <cstdlib>

namespace agent::storage::model::entity {

OpLogRow OpLogRow::fromRawRow(const db::RawRow& r) {
    OpLogRow o;
    o.oplog_id    = std::atoll(r.get("oplog_id").c_str());
    o.project_id  = std::atoll(r.get("project_id").c_str());
    o.conv_id     = std::atoll(r.get("conv_id").c_str());
    o.msg_id      = std::atoll(r.get("msg_id").c_str());
    o.roundid     = std::atoll(r.get("roundid").c_str());
    o.logtype     = r.get("logtype");
    o.content     = r.get("content");
    o.createtime  = std::atoll(r.get("createtime").c_str());
    return o;
}

std::vector<OpLogRow> OpLogRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<OpLogRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity