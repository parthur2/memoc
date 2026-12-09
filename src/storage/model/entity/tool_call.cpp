// model/entity/tool_call.cpp —— ToolCallRow 转换实现
#include "storage/model/entity/tool_call.h"

#include <cstdlib>

namespace agent::storage::model::entity {

ToolCallRow ToolCallRow::fromRawRow(const db::RawRow& r) {
    ToolCallRow t;
    t.toolcall_id = std::atoll(r.get("toolcall_id").c_str());
    t.project_id  = std::atoll(r.get("project_id").c_str());
    t.conv_id     = std::atoll(r.get("conv_id").c_str());
    t.msg_id      = std::atoll(r.get("msg_id").c_str());
    t.roundid       = std::atoll(r.get("roundid").c_str());
    t.subid         = std::atoll(r.get("subid").c_str());
    t.tool_name     = r.get("tool_name");
    t.input         = r.get("input");
    t.output        = r.get("output");
    t.createtime    = std::atoll(r.get("createtime").c_str());
    t.durations_ms  = std::atoll(r.get("durations_ms").c_str());
    t.status        = r.get("status");
    t.errormsg      = r.get("errormsg");
    t.tag           = r.get("tag");
    return t;
}

std::vector<ToolCallRow> ToolCallRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<ToolCallRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity