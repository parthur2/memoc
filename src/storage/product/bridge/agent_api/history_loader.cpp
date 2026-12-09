// product/bridge/agent_api/history_loader.cpp —— 历史拉取实现
// 通过 Storage::messages(pid).listBy 走 model 层,反序列化成 infra::Message。
#include "storage/product/bridge/agent_api/history_loader.h"

#include "storage/model/entity/message.h"
#include "storage/product/bridge/facade/storage.h"

namespace agent::storage::product::bridge {

namespace {

agent::infra::Message toInfra(const agent::storage::model::entity::MessageRow& r) {
    agent::infra::Message m;
    m.message_id = r.message_row_id;
    if (r.role == "user")      m.role = agent::infra::MessageRole::User;
    else if (r.role == "assistant") m.role = agent::infra::MessageRole::Assistant;
    else if (r.role == "system")    m.role = agent::infra::MessageRole::System;
    else if (r.role == "tool")      m.role = agent::infra::MessageRole::Tool;
    else                       m.role = agent::infra::MessageRole::User;
    m.content = r.content;
    m.thinking.clear();
    m.tool_call_id.clear();
    m.name.clear();
    m.image_urls.clear();
    return m;
}

}  // namespace

std::vector<agent::infra::Message> HistoryLoader::load(long long pid,
                                                         long long rowid,
                                                         int limit,
                                                         bool ascending,
                                                         std::string* err) {
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return {}; }
    auto rows = st.messages(pid).listBy(pid, rowid, limit, ascending, err);
    std::vector<agent::infra::Message> out;
    out.reserve(rows.size());
    for (const auto& r : rows) out.push_back(toInfra(r));
    return out;
}

// since_ms <= 0:全量(语义同 load)
// listSince 已是按 id 升序
std::vector<agent::infra::Message> HistoryLoader::loadSince(long long pid,
                                                              long long rowid,
                                                              long long since_ms,
                                                              int limit,
                                                              bool ascending,
                                                              std::string* err) {
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return {}; }
    std::vector<agent::storage::model::entity::MessageRow> rows;
    if (since_ms > 0) {
        rows = st.messages(pid).listSince(pid, rowid, since_ms, err);
        (void)limit; (void)ascending;
    } else {
        rows = st.messages(pid).listBy(pid, rowid, limit, ascending, err);
    }
    std::vector<agent::infra::Message> out;
    out.reserve(rows.size());
    for (const auto& r : rows) out.push_back(toInfra(r));
    return out;
}

}  // namespace agent::storage::product::bridge
