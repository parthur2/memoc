// product/bridge/midware_api/chat_query_api.h —— midware 侧历史/计数/provider+endpoint+model CRUD
// midware 侧历史/计数查询 + Provider/Endpoint/Model 写入入口(替代旧 SessionDb/MessageDb/ToolCallDb)。
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "storage/model/entity/message.h"
#include "storage/model/entity/op_log.h"
#include "storage/model/entity/provider.h"
#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/tool_call.h"

namespace agent::storage::product::bridge {

struct MessageView {
    long long   message_id = 0;
    long long   session_id = 0;
    long long   project_id = 0;
    long long   round_id = 0;
    std::string role;
    std::string content;
    long long   created_at = 0;
};

class ChatQueryApi {
public:
    static ChatQueryApi& instance();

    // 历史
    std::vector<MessageView> listMessages(long long pid, long long rowid,
                                            int limit, bool ascending, std::string* err);
    // 会话
    std::vector<agent::storage::model::entity::ConversationRow>
        listSessions(long long pid, std::string* err);
    // 工具调用
    std::vector<agent::storage::model::entity::ToolCallRow>
        listToolCalls(long long pid, long long conv_id, std::string* err);
    // ---- 计数（入参一律是**会话行号** = conversationlist.id = roundlist.convId）----
    // 该会话落库的**全部**执行轮数（不限 subid，含子 agent 的轮）；查询失败返回 -1。
    long long countRounds(long long pid, long long conv_row_id, std::string* err);
    // 该会话（conversationlist.id）下的消息行数。
    long long countMessages(long long pid, long long conv_row_id);

    // ---- Worker-6 注册库扩面(provider/endpoint/model CRUD)----
    bool updateEndpoint(long long id, const agent::storage::model::entity::EndpointRow& row,
                        std::string* err);
    bool setDefaultEndpoint(long long provider_id, long long endpoint_id, std::string* err);
    bool deleteAllEndpointByProvider(long long provider_id, std::string* err);
    bool updateModel(long long id, const agent::storage::model::entity::ModelRow& row,
                     std::string* err);
    bool setDefaultModel(long long id, std::string* err);
    agent::storage::model::entity::ModelRow getDefaultModel(std::string* err);
    std::vector<agent::storage::model::entity::ModelRow> listAllModelsAcrossProviders();

    // ---- Worker-6 新增:project 库 session/message/round/toolcall/oplog/subagent CRUD ----
    // session
    bool getSession(long long pid, long long sid, agent::storage::model::entity::ConversationRow* out,
                    std::string* err);
    std::vector<agent::storage::model::entity::ConversationRow>
        listSessionsByStatus(long long pid, int status, std::string* err);
    bool setSessionConfig(long long pid, long long sid, std::string_view config_json,
                          std::string* err);
    bool touchSession(long long pid, long long sid, std::string* err);
    // message
    bool getMessage(long long pid, long long msg_id,
                    agent::storage::model::entity::MessageRow* out, std::string* err);
    bool markMessageStatus(long long pid, long long msg_id, int status, std::string* err);
    std::vector<agent::storage::model::entity::MessageRow>
        listMessagesSince(long long pid, long long cid, long long since_ms, std::string* err);
    std::vector<agent::storage::model::entity::MessageRow>
        listMessagesByStatus(long long pid, int status, std::string* err);
    // round —— 按**业务键** (cid, subid, round_no) 寻址；round_no = 会话累计轮号
    // （不是 roundlist.id —— 那是项目内全局自增 PK，与轮号不是一回事）。
    bool getRound(long long pid, long long cid, int subid, int round_no,
                  agent::storage::model::entity::RoundRow* out, std::string* err);
    bool markRoundEnd(long long pid, long long cid, int subid, int round_no,
                      long long lastupdate_ms, std::string* err);
    // tool call
    bool getToolCall(long long pid, long long toolcall_id,
                     agent::storage::model::entity::ToolCallRow* out, std::string* err);
    bool setToolCallResult(long long pid, long long toolcall_id, std::string_view output,
                           std::string_view status, std::string_view errormsg, long long dur_ms,
                           std::string* err);
    // oplog
    std::vector<agent::storage::model::entity::OpLogRow>
        listOpLogsByRound(long long pid, long long roundid, std::string* err);
    std::vector<agent::storage::model::entity::OpLogRow>
        listOpLogsByLevel(long long pid, long long cid, std::string_view level, std::string* err);
    // subagent
    bool getSubAgent(long long pid, long long subid,
                     agent::storage::model::entity::SubAgentRow* out, std::string* err);
    bool setSubAgentTitle(long long pid, long long subid, std::string_view title, std::string* err);
    bool setSubAgentMType(long long pid, long long subid, int mtype, std::string* err);
};

}  // namespace agent::storage::product::bridge