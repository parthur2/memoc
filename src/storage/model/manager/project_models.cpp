// model/manager/project_models.cpp —— ProjectModels 实现
#include "manager/project_models.h"

#include "project/message/message_model.h"
#include "project/message_queue/message_queue_model.h"
#include "project/op_log/op_log_model.h"
#include "project/project/project_table_model.h"
#include "project/round/round_model.h"
#include "project/session/session_model.h"
#include "project/subagent/subagent_model.h"
#include "project/tool_call/tool_call_model.h"
#include "read_model/log_read_model.h"
#include "read_model/tree_read_model.h"

namespace agent::storage::model {

ProjectModels::ProjectModels(db::DbManager& dbm) : mgr_(dbm) {
    session_.reset(new SessionModel(mgr_));
    msg_.reset(new MessageModel(mgr_));
    round_.reset(new RoundModel(mgr_));
    tc_.reset(new ToolCallModel(mgr_));
    oplog_.reset(new OpLogModel(mgr_));
    sa_.reset(new SubAgentModel(mgr_));
    ptable_.reset(new ProjectTableModel(mgr_));
    queue_.reset(new MessageQueueModel(mgr_));
    log_read_.reset(new LogReadModel(mgr_));
    tree_read_.reset(new TreeReadModel(mgr_));
}

ProjectModels::~ProjectModels() = default;

SessionModel&  ProjectModels::sessions()  { return *session_; }
MessageModel&  ProjectModels::messages()  { return *msg_; }
RoundModel&    ProjectModels::rounds()    { return *round_; }
ToolCallModel& ProjectModels::toolcalls() { return *tc_; }
OpLogModel&    ProjectModels::oplogs()    { return *oplog_; }
SubAgentModel& ProjectModels::subagents() { return *sa_; }
ProjectTableModel& ProjectModels::project_table() { return *ptable_; }
MessageQueueModel& ProjectModels::message_queues() { return *queue_; }
LogReadModel&  ProjectModels::log_read()  { return *log_read_; }
TreeReadModel& ProjectModels::tree_read() { return *tree_read_; }

}  // namespace agent::storage::model
