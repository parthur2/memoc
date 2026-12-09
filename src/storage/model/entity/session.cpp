// model/entity/session.cpp —— 会话 row 转换实现
#include "storage/model/entity/session.h"

#include <cstdlib>

namespace agent::storage::model::entity {

ConversationRow ConversationRow::fromRawRow(const db::RawRow& r) {
    ConversationRow c;
    c.conv_id          = std::atoll(r.get("conv_id").c_str());
    c.project_id       = std::atoll(r.get("project_id").c_str());
    c.conversation_id  = r.get("conversation_id");
    c.title            = r.get("title");
    c.config           = r.get("config");
    c.createtime       = std::atoll(r.get("createtime").c_str());
    c.lastupdate       = std::atoll(r.get("lastupdate").c_str());
    c.parent_id        = std::atoll(r.get("parent_id").c_str());
    c.is_delete        = std::atoi(r.get("is_delete").c_str());
    c.status           = std::atoi(r.get("status").c_str());
    return c;
}

std::vector<ConversationRow> ConversationRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<ConversationRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

SessionRow SessionRow::fromRawRow(const db::RawRow& r) {
    SessionRow s;
    s.session_id       = std::atoll(r.get("session_id").c_str());
    s.conversation_id  = r.get("conversation_id");
    s.project_id       = std::atoll(r.get("project_id").c_str());
    s.title            = r.get("title");
    s.round_count      = std::atoll(r.get("round_count").c_str());
    s.created_at       = std::atoll(r.get("created_at").c_str());
    s.updated_at       = std::atoll(r.get("updated_at").c_str());
    s.window_id        = std::atoll(r.get("window_id").c_str());
    s.parent_id        = std::atoll(r.get("parent_id").c_str());
    s.conv_status      = std::atoi(r.get("conv_status").c_str());
    return s;
}

std::vector<SessionRow> SessionRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<SessionRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

SubAgentRow SubAgentRow::fromRawRow(const db::RawRow& r) {
    SubAgentRow s;
    s.subid           = std::atoll(r.get("subid").c_str());
    s.project_id      = std::atoll(r.get("project_id").c_str());
    s.modelid         = std::atoll(r.get("modelid").c_str());
    s.agent_id        = std::atoll(r.get("agent_id").c_str());
    s.conv_id           = std::atoll(r.get("conv_id").c_str());
    s.msg_id            = std::atoll(r.get("msg_id").c_str());
    s.title           = r.get("title");
    s.message         = r.get("message");
    s.summary         = r.get("summary");
    s.result          = r.get("result");
    s.result_summary  = r.get("result_summary");
    s.mtype           = std::atoi(r.get("mtype").c_str());
    s.runstatus       = std::atoi(r.get("runstatus").c_str());
    s.errormsg        = r.get("errormsg");
    s.file_changes    = r.get("file_changes");
    s.usage_tokens    = std::atoll(r.get("usage_tokens").c_str());
    s.performtk       = std::atof(r.get("performtk").c_str());
    s.tasksteps       = r.get("tasksteps");
    s.launch_kind     = std::atoi(r.get("launch_kind").c_str());
    s.resumed_from    = std::atoll(r.get("resumed_from").c_str());
    s.createtime      = std::atoll(r.get("createtime").c_str());
    s.lastupdate      = std::atoll(r.get("lastupdate").c_str());
    return s;
}

std::vector<SubAgentRow> SubAgentRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<SubAgentRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity