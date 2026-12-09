// model/entity/message.cpp —— MessageRow / SessionLogRow 转换实现
#include "storage/model/entity/message.h"

#include <cstdlib>

namespace agent::storage::model::entity {

MessageRow MessageRow::fromRawRow(const db::RawRow& r) {
    MessageRow m;
    m.session_id       = std::atoll(r.get("session_id").c_str());
    m.conversation_id  = r.get("conversation_id");
    m.project_id       = std::atoll(r.get("project_id").c_str());
    m.round_id         = std::atoll(r.get("round_id").c_str());
    m.role             = r.get("role");
    m.content          = r.get("content");
    m.created_at       = std::atoll(r.get("created_at").c_str());
    m.status           = r.get("status");
    m.message_row_id   = std::atoll(r.get("message_row_id").c_str());
    // 宽视图字段：窄视图没查这几列 ⇒ RawRow::get 返回空串/0（缺列不报错）。
    m.result_summary   = r.get("result_summary");
    m.tasksteps        = r.get("tasksteps");
    m.usage_tokens     = std::atoll(r.get("usage_tokens").c_str());
    m.runstatus        = std::atoi(r.get("runstatus").c_str());
    return m;
}

std::vector<MessageRow> MessageRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<MessageRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

SessionLogRow SessionLogRow::fromRawRow(const db::RawRow& r) {
    SessionLogRow s;
    s.conversation_id = r.get("conversation_id");
    s.project_id      = std::atoll(r.get("project_id").c_str());
    s.round_id        = std::atoll(r.get("round_id").c_str());
    s.ts_ms           = std::atoll(r.get("ts_ms").c_str());
    s.log_type        = r.get("log_type");
    s.content         = r.get("content");
    s.status          = r.get("status");
    return s;
}

std::vector<SessionLogRow> SessionLogRow::fromRawRows(const std::vector<db::RawRow>& rs) {
    std::vector<SessionLogRow> out;
    out.reserve(rs.size());
    for (auto& r : rs) out.push_back(fromRawRow(r));
    return out;
}

}  // namespace agent::storage::model::entity