// model/entity/session.h —— 会话相关行结构（SessionRow / ConversationRow / SubAgentRow）
// 对应 project.db.conversationlist / subagentlist 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

// project.db.conversationlist 表真源行
struct ConversationRow {
    long long   conv_id = 0;        // 会话行号（conversationlist.conv_id，全局自增 PK）
    long long   project_id = 0;
    std::string conversation_id;   // 业务会话 ID（字符串，外部可见）
    std::string title;
    std::string config;          // JSON: title_locked/agent_name/cwd/window_id/mcp_status
    long long   createtime = 0;
    long long   lastupdate = 0;
    long long   parent_id = 0;
    int         is_delete = 0;
    int         status = 0;

    static ConversationRow fromRawRow(const db::RawRow& r);
    static std::vector<ConversationRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

// 门面视图（Storage 业务层使用的形状）
struct SessionRow {
    long long   session_id = 0;
    std::string conversation_id;
    long long   project_id = 0;
    std::string title;
    bool        title_locked = false;
    long long   agent_id = 0;   ///< 所属 Agent（registry.db.agentlist.agent_id；0 = 未指定）
    std::string cwd;
    std::string state;
    int         exit_code = 0;
    bool        has_exit_code = false;
    long long   round_count = 0;
    long long   created_at = 0;
    long long   updated_at = 0;
    long long   closed_at = 0;
    long long   window_id = 0;
    std::string mcp_status;
    long long   parent_id = 0;
    int         conv_status = 0;

    static SessionRow fromRawRow(const db::RawRow& r);
    static std::vector<SessionRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

// project.db.subagentlist 表
struct SubAgentRow {
    long long   subid = 0;
    long long   project_id = 0;
    long long   modelid = 0;
    long long   agent_id = 0;
    long long   conv_id = 0;    // 所属会话（= conversationlist.conv_id）
    long long   msg_id = 0;     // 所属消息（= messagelist.msg_id；0 = 还没归属到消息）
    std::string title;
    std::string message;
    std::string summary;
    std::string result;
    std::string result_summary;
    int         mtype = 0;
    int         runstatus = 0;     // 运行状态：0=已创建 1=运行中 2=已完成 3=失败 4=已中断可恢复
    std::string errormsg;          // 失败原因（空串 = 无错误）
    std::string file_changes;      // 文件改动清单（<changelist> XML 原文；空串 = 无改动）
    long long   usage_tokens = 0;   // 该子 Agent 各轮的 token 合计（失败/中断也算已烧掉的成本）
    double      performtk = 0.0;    // 该子 Agent 各轮 performtk 的平均值（token/秒）
    std::string tasksteps;          // 该子 Agent 自报的任务步骤清单（<section tp=tasksteps> 原文）
    int         launch_kind = 0;     // 派生方式：0=未知/老数据 1=串行(agent_invoke) 2=并行(agent_spawn)
    long long   resumed_from = 0;    // 重开血缘：0=原始 spawn 出来的；>0=从那个 subid 重开出来的
    long long   createtime = 0;
    long long   lastupdate = 0;

    static SubAgentRow fromRawRow(const db::RawRow& r);
    static std::vector<SubAgentRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity