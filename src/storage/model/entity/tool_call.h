// model/entity/tool_call.h —— 工具调用行结构（ToolCallRow）
// 对应 project.db.toolcalls 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

struct ToolCallRow {
    long long   toolcall_id = 0;  // toolcalls.toolcall_id（项目内全局自增 PK）
    long long   project_id = 0;
    long long   conv_id = 0;      // 所属会话（= conversationlist.conv_id）
    long long   msg_id = 0;       // 所属消息（= messagelist.msg_id；0 = 本轮无消息）
    long long   roundid = 0;      // 所属轮次（= roundlist.round_id）
    long long   subid = 0;        // 归属的子 Agent（0 = 主会话 / >0 = 子 Agent 的 subid）
    std::string tool_name;
    std::string input;
    std::string output;
    long long   createtime = 0;
    long long   durations_ms = 0;
    std::string status;        // done | error
    std::string errormsg;
    // 🔴 短唯一标签（去重键）：与实时事件里的同一个标签 ⇒ 前端按标签去重（老行为空串）。
    std::string tag;

    static ToolCallRow fromRawRow(const db::RawRow& r);
    static std::vector<ToolCallRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity