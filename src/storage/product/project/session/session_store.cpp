// product/session/session_store.cpp —— 会话业务流实现
#include "session/session_store.h"

#include "storage/model/project/message/message_model.h"
#include "storage/model/project/op_log/op_log_model.h"
#include "storage/model/project/round/round_model.h"
#include "storage/model/project/subagent/subagent_model.h"
#include "storage/model/project/tool_call/tool_call_model.h"

namespace agent::storage::product {

using agent::storage::model::entity::ConversationRow;

long long SessionStore::createSession(const agent::storage::model::SessionSpec& spec, std::string* err) {
    // 业务规则：conversation_id 必须非空
    if (spec.conversation_id.empty()) {
        if (err) *err = "conversation_id required";
        return 0;
    }
    return model_.create(spec, err);
}

bool SessionStore::renameSession(long long pid, long long sid, std::string_view title,
                                  std::string* err) {
    return model_.rename(pid, sid, title, err);
}

bool SessionStore::renameSessionIfEmpty(long long pid, long long sid, std::string_view title,
                                         std::string* err) {
    return model_.renameIfEmpty(pid, sid, title, err);
}

bool SessionStore::purgeSession(long long pid, long long sid, std::string* err) {
    if (sid <= 0) {
        if (err) *err = "purgeSession: 会话行号无效";
        return false;
    }
    // 子表先删、会话行最后删：中途失败时会话行还在，用户可重试，不会留下"看不见的会话"。
    // 子表删了 0 行不是错误（该表本来就没这个会话的行）——只有 SQL 报错才算失败。
    auto step = [err](auto& m, const char* table, long long p, long long s) {
        std::string e;
        const bool ok = m.deleteByConv(p, s, &e);
        if (ok || e.empty()) return true;
        if (err) *err = std::string("purgeSession: 清 ") + table + " 失败: " + e;
        return false;
    };
    if (!step(proj_.messages(), "messagelist", pid, sid)) return false;
    if (!step(proj_.rounds(), "roundlist", pid, sid)) return false;
    if (!step(proj_.toolcalls(), "toolcalls", pid, sid)) return false;
    if (!step(proj_.oplogs(), "oplogs", pid, sid)) return false;
    if (!step(proj_.subagents(), "subagentlist", pid, sid)) return false;
    std::string e;
    if (!model_.hardDelete(pid, sid, &e) && !e.empty()) {
        if (err) *err = "purgeSession: 删 conversationlist 行失败: " + e;
        return false;
    }
    return true;
}

bool SessionStore::updateStatus(long long pid, long long sid, int status, std::string* err) {
    return model_.updateStatus(pid, sid, status, err);
}

std::vector<ConversationRow> SessionStore::listSessions(long long pid, std::string* err) {
    return model_.listAll(pid, err);
}

bool SessionStore::getSession(long long pid, long long sid, ConversationRow* out,
                              std::string* err) {
    return model_.get(pid, sid, out, err);
}

std::vector<ConversationRow> SessionStore::listByStatus(long long pid, int status,
                                                       std::string* err) {
    return model_.listByStatus(pid, status, err);
}

bool SessionStore::setConfig(long long pid, long long sid, std::string_view config_json,
                             std::string* err) {
    return model_.setConfig(pid, sid, config_json, err);
}

bool SessionStore::touch(long long pid, long long sid, std::string* err) {
    return model_.touch(pid, sid, err);
}

bool SessionStore::findByConversation(long long pid, std::string_view cid,
                                      model::entity::ConversationRow* out, std::string* err) {
    return model_.findByConversation(pid, cid, out, err);
}

}  // namespace agent::storage::product