// model/entity/round.cpp —— RoundRow 转换实现
#include "storage/model/entity/round.h"

#include <cstdlib>

namespace agent::storage::model::entity {

RoundRow RoundRow::fromRawRow(const db::RawRow& r) {
    RoundRow x;
    x.round_id       = std::atoll(r.get("round_id").c_str());
    // conv_round = 有效轮号：只在 listByMessageIds 的查询里带出来（round_no 或会话内行序）；
    // 别处缺这列 ⇒ 0。
    x.conv_round    = std::atoll(r.get("conv_round").c_str());
    x.project_id    = std::atoll(r.get("project_id").c_str());
    x.conv_id       = std::atoll(r.get("conv_id").c_str());
    x.subid         = std::atoll(r.get("subid").c_str());
    x.msg_id        = std::atoll(r.get("msg_id").c_str());
    x.round_no      = std::atoll(r.get("round_no").c_str());
    x.rtype         = std::atoll(r.get("rtype").c_str());
    x.model_id      = r.get("model_id");
    x.systemmsg     = r.get("systemmsg");
    x.usermsg       = r.get("usermsg");
    x.insert_msg    = r.get("insert_msg");
    x.compressed_ctx = r.get("compressed_ctx");
    x.error          = r.get("error");
    x.think         = r.get("think");
    x.content       = r.get("content");
    x.toolcalls     = r.get("toolcalls");
    x.section       = r.get("section");
    x.usage         = r.get("usage");
    x.createtime    = std::atoll(r.get("createtime").c_str());
    x.lastupdate    = std::atoll(r.get("lastupdate").c_str());
    x.usage_tokens  = std::atoll(r.get("usage_tokens").c_str());
    x.performtk     = std::atof(r.get("performtk").c_str());
    return x;
}

std::vector<RoundRow> RoundRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<RoundRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity