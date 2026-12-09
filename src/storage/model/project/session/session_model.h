// model/session/session_model.h —— SessionModel（针对 conversationlist 表）
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/session.h"

namespace agent::storage::model {

struct SessionSpec {
    long long   project_id = 0;
    std::string conversation_id;
    std::string title;
    long long   agent_id = 0;  ///< 所属 Agent（registry.db.agentlist.agent_id；0 = 未指定）
    std::string cwd;
    int         window_id = 0;
    std::string mcp_status = "off";
};

class SessionModel {
private:
    friend class ProjectModels;
    explicit SessionModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    long long create(const SessionSpec& spec, std::string* err);
    bool rename(long long pid, long long sid, std::string_view title, std::string* err);
    bool renameIfEmpty(long long pid, long long sid, std::string_view title, std::string* err);
    bool touch(long long pid, long long sid, std::string* err);
    bool updateStatus(long long pid, long long sid, int status, std::string* err);
    std::vector<entity::ConversationRow> listAll(long long pid, std::string* err);
    bool get(long long pid, long long sid, entity::ConversationRow* out, std::string* err);
    bool findByConversation(long long pid, std::string_view cid,
                             entity::ConversationRow* out, std::string* err);
    std::vector<entity::ConversationRow> listByStatus(long long pid, int status, std::string* err);
    bool setConfig(long long pid, long long sid, std::string_view config_json, std::string* err);
    // 只删 conversationlist 这一行（子表级联在 product 层 SessionStore::purgeSession）。
    bool hardDelete(long long pid, long long sid, std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
};

}  // namespace agent::storage::model