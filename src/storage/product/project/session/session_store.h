// product/session/session_store.h —— 会话业务流程封装
#pragma once

#include <string>
#include <vector>

#include "storage/model/manager/model_manager.h"
#include "storage/model/project/session/session_model.h"
#include "storage/model/entity/session.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class SessionStore {
public:
    friend class ::agent::storage::Storage;
    SessionStore(model::SessionModel& m, model::ProjectModels& proj) : model_(m), proj_(proj) {}

    long long createSession(const model::SessionSpec& spec, std::string* err);
    bool renameSession(long long pid, long long sid, std::string_view title, std::string* err);
    // 只在 title 为空时写(自动标题专用;判据 = model 层 renameIfEmpty 的 WHERE title='')
    bool renameSessionIfEmpty(long long pid, long long sid, std::string_view title, std::string* err);
    // 会话级联真删：messagelist / roundlist / toolcalls / oplogs / subagentlist + conversationlist 行。
    // 子表先删、会话行最后删（中途失败时行还在，可重试）。0 行不算失败。
    bool purgeSession(long long pid, long long sid, std::string* err);
    bool updateStatus(long long pid, long long sid, int status, std::string* err);
    std::vector<model::entity::ConversationRow> listSessions(long long pid, std::string* err);
    bool getSession(long long pid, long long sid, model::entity::ConversationRow* out,
                    std::string* err);
    std::vector<model::entity::ConversationRow> listByStatus(long long pid, int status,
                                                              std::string* err);
    bool setConfig(long long pid, long long sid, std::string_view config_json,
                   std::string* err);
    bool touch(long long pid, long long sid, std::string* err);
    // 按**业务** conversation_id 找会话行（midware 侧「cid → 会话行号」的入口）。
    bool findByConversation(long long pid, std::string_view cid,
                            model::entity::ConversationRow* out, std::string* err);

private:
    model::SessionModel& model_;
    // 子表 model（会话的子表：消息/轮次/工具/日志/子 agent）——级联真删要用。
    model::ProjectModels& proj_;
};

}  // namespace agent::storage::product