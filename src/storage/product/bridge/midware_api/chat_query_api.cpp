// product/bridge/midware_api/chat_query_api.cpp —— 查询门面实现
#include "storage/product/bridge/midware_api/chat_query_api.h"

#include "storage/product/bridge/facade/storage.h"
#include "storage/product/project/message/message_store.h"
#include "storage/product/project/op_log/op_log_store.h"
#include "storage/product/project/round/round_store.h"
#include "storage/product/project/session/session_store.h"
#include "storage/product/project/subagent/subagent_store.h"
#include "storage/product/project/tool_call/tool_call_store.h"
#include "storage/product/register/provider/provider_store.h"

namespace agent::storage::product::bridge {

ChatQueryApi& ChatQueryApi::instance() {
    static ChatQueryApi s;
    return s;
}

std::vector<MessageView> ChatQueryApi::listMessages(long long pid, long long rowid,
                                                      int limit, bool ascending, std::string* err) {
    auto rows = agent::storage::Storage::instance().messages(pid).listBy(pid, rowid, limit, ascending, err);
    std::vector<MessageView> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        MessageView m;
        m.message_id = r.message_row_id;
        m.session_id = r.session_id;
        m.project_id = r.project_id;
        m.round_id = r.round_id;
        m.role = r.role;
        m.content = r.content;
        m.created_at = r.created_at;
        out.push_back(std::move(m));
    }
    return out;
}

std::vector<agent::storage::model::entity::ConversationRow>
ChatQueryApi::listSessions(long long pid, std::string* err) {
    return agent::storage::Storage::instance().sessions(pid).listSessions(pid, err);
}

// 主会话视角：只取 subid=0 的工具调用（子 Agent 的工具调用不进主会话视图）。
std::vector<agent::storage::model::entity::ToolCallRow>
ChatQueryApi::listToolCalls(long long pid, long long conv_id, std::string* err) {
    return agent::storage::Storage::instance().toolcalls(pid).listByMain(pid, conv_id, err);
}

long long ChatQueryApi::countRounds(long long pid, long long conv_row_id, std::string* err) {
    // conv_row_id = **会话行号**（conversationlist.id）= roundlist.convId ⇒ 正好是
    // 「该会话下的全部轮数」这个口径 ⇒ 走 RoundModel::countAllByConv。
    // 🔴 历史教训：这里原先把 rowid 转成字符串当**业务 conversationId** 传给
    //    MessageModel::countRounds，而那个方法又完全不拼进 WHERE ⇒ 返回**全库**行数。
    //    两处口径打架 ⇒ 现在统一走「会话行号」这一条路，父级明确。
    return agent::storage::Storage::instance().rounds(pid).countAllByConv(pid, conv_row_id, err);
}

long long ChatQueryApi::countMessages(long long pid, long long conv_row_id) {
    return agent::storage::Storage::instance().messages(pid).countMessages(pid, conv_row_id);
}

// ---- Worker-6 注册库:Provider/Endpoint/Model ----

bool ChatQueryApi::updateEndpoint(long long id,
                                   const agent::storage::model::entity::EndpointRow& row,
                                   std::string* err) {
    return agent::storage::Storage::instance().providers().updateEndpoint(id, row, err);
}

bool ChatQueryApi::setDefaultEndpoint(long long provider_id, long long endpoint_id,
                                       std::string* err) {
    return agent::storage::Storage::instance().providers().setDefaultEndpoint(provider_id, endpoint_id, err);
}

bool ChatQueryApi::deleteAllEndpointByProvider(long long provider_id, std::string* err) {
    return agent::storage::Storage::instance().providers().deleteAllByProvider(provider_id, err);
}

bool ChatQueryApi::updateModel(long long id,
                                const agent::storage::model::entity::ModelRow& row,
                                std::string* err) {
    return agent::storage::Storage::instance().providers().updateModel(id, row, err);
}

bool ChatQueryApi::setDefaultModel(long long id, std::string* err) {
    return agent::storage::Storage::instance().providers().setDefaultModel(id, err);
}

agent::storage::model::entity::ModelRow ChatQueryApi::getDefaultModel(std::string* err) {
    return agent::storage::Storage::instance().providers().getDefaultModel(err);
}

std::vector<agent::storage::model::entity::ModelRow>
ChatQueryApi::listAllModelsAcrossProviders() {
    std::string err;
    return agent::storage::Storage::instance().providers().listAllAcrossProviders(&err);
}

// ---- Worker-6 新增:project 库 ----

// session ----
bool ChatQueryApi::getSession(long long pid, long long sid,
                               agent::storage::model::entity::ConversationRow* out,
                               std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().sessions(pid).getSession(pid, sid, out, err);
}

std::vector<agent::storage::model::entity::ConversationRow>
ChatQueryApi::listSessionsByStatus(long long pid, int status, std::string* err) {
    return agent::storage::Storage::instance().sessions(pid).listByStatus(pid, status, err);
}

bool ChatQueryApi::setSessionConfig(long long pid, long long sid, std::string_view config_json,
                                     std::string* err) {
    return agent::storage::Storage::instance().sessions(pid).setConfig(pid, sid, config_json, err);
}

bool ChatQueryApi::touchSession(long long pid, long long sid, std::string* err) {
    return agent::storage::Storage::instance().sessions(pid).touch(pid, sid, err);
}

// message ----
bool ChatQueryApi::getMessage(long long pid, long long msg_id,
                               agent::storage::model::entity::MessageRow* out,
                               std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().messages(pid).get(pid, msg_id, out, err);
}

bool ChatQueryApi::markMessageStatus(long long pid, long long msg_id, int status,
                                      std::string* err) {
    return agent::storage::Storage::instance().messages(pid).markStatus(pid, msg_id, status, err);
}

std::vector<agent::storage::model::entity::MessageRow>
ChatQueryApi::listMessagesSince(long long pid, long long cid, long long since_ms,
                                 std::string* err) {
    return agent::storage::Storage::instance().messages(pid).listSince(pid, cid, since_ms, err);
}

std::vector<agent::storage::model::entity::MessageRow>
ChatQueryApi::listMessagesByStatus(long long pid, int status, std::string* err) {
    return agent::storage::Storage::instance().messages(pid).listByRunStatus(pid, status, err);
}

// round ----
bool ChatQueryApi::getRound(long long pid, long long cid, int subid, int round_no,
                             agent::storage::model::entity::RoundRow* out,
                             std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().rounds(pid).get(pid, cid, subid, round_no, out, err);
}

bool ChatQueryApi::markRoundEnd(long long pid, long long cid, int subid, int round_no,
                                 long long lastupdate_ms, std::string* err) {
    return agent::storage::Storage::instance().rounds(pid).markEnd(pid, cid, subid, round_no, lastupdate_ms, err);
}

// tool call ----
bool ChatQueryApi::getToolCall(long long pid, long long toolcall_id,
                                agent::storage::model::entity::ToolCallRow* out,
                                std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().toolcalls(pid).get(pid, toolcall_id, out, err);
}

bool ChatQueryApi::setToolCallResult(long long pid, long long toolcall_id,
                                      std::string_view output, std::string_view status,
                                      std::string_view errormsg, long long dur_ms,
                                      std::string* err) {
    return agent::storage::Storage::instance().toolcalls(pid).setResult(
        pid, toolcall_id, output, status, errormsg, dur_ms, err);
}

// oplog ----
std::vector<agent::storage::model::entity::OpLogRow>
ChatQueryApi::listOpLogsByRound(long long pid, long long roundid, std::string* err) {
    return agent::storage::Storage::instance().oplogs(pid).listByRound(pid, roundid, err);
}

std::vector<agent::storage::model::entity::OpLogRow>
ChatQueryApi::listOpLogsByLevel(long long pid, long long cid, std::string_view level,
                                 std::string* err) {
    return agent::storage::Storage::instance().oplogs(pid).listByLevel(pid, cid, level, err);
}

// subagent ----
bool ChatQueryApi::getSubAgent(long long pid, long long subid,
                                agent::storage::model::entity::SubAgentRow* out,
                                std::string* err) {
    if (!out) { if (err) *err = "out is null"; return false; }
    return agent::storage::Storage::instance().subagents(pid).get(pid, subid, out, err);
}

bool ChatQueryApi::setSubAgentTitle(long long pid, long long subid, std::string_view title,
                                     std::string* err) {
    return agent::storage::Storage::instance().subagents(pid).setTitle(pid, subid, title, err);
}

bool ChatQueryApi::setSubAgentMType(long long pid, long long subid, int mtype, std::string* err) {
    return agent::storage::Storage::instance().subagents(pid).setMType(pid, subid, mtype, err);
}

}  // namespace agent::storage::product::bridge