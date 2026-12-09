// model/manager/project_models.h —— project.db 的 Model sub-manager。
// 持有八个单表 Model（Session/Message/Round/ToolCall/OpLog/SubAgent/ProjectTable/MessageQueue）
// + 两个跨表读模型（LogReadModel / TreeReadModel），由 ModelManager 独占持有。
#pragma once

#include <memory>

#include "storage/db/db_manager.h"

namespace agent::storage::model {

class SessionModel;
class MessageModel;
class RoundModel;
class ToolCallModel;
class OpLogModel;
class SubAgentModel;
class ProjectTableModel;
class MessageQueueModel;
class LogReadModel;
class TreeReadModel;

class ProjectModels {
public:
    explicit ProjectModels(db::DbManager& dbm);
    ~ProjectModels();

    SessionModel&  sessions();
    MessageModel&  messages();
    RoundModel&    rounds();
    ToolCallModel& toolcalls();
    OpLogModel&    oplogs();
    SubAgentModel& subagents();
    ProjectTableModel& project_table();
    MessageQueueModel& message_queues();

    // 跨表读模型（SQL 拼装归 model 层；业务口径归 product 层）。
    LogReadModel&  log_read();
    TreeReadModel& tree_read();

private:
    ProjectModels(const ProjectModels&) = delete;
    ProjectModels& operator=(const ProjectModels&) = delete;

    db::DbManager& mgr_;
    std::unique_ptr<SessionModel>      session_;
    std::unique_ptr<MessageModel>      msg_;
    std::unique_ptr<RoundModel>        round_;
    std::unique_ptr<ToolCallModel>     tc_;
    std::unique_ptr<OpLogModel>        oplog_;
    std::unique_ptr<SubAgentModel>     sa_;
    std::unique_ptr<ProjectTableModel> ptable_;
    std::unique_ptr<MessageQueueModel> queue_;
    std::unique_ptr<LogReadModel>      log_read_;
    std::unique_ptr<TreeReadModel>     tree_read_;
};

}  // namespace agent::storage::model
