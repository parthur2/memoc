// model/entity/message.h —— 消息行结构（MessageRow / SessionLogRow）
// 对应 project.db.messagelist 表；SessionLogRow 是 messagelist 的视图。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

// 门面视图（messagelist 的视图）
struct MessageRow {
    long long   session_id = 0;
    std::string conversation_id;
    long long   project_id = 0;
    long long   round_id = 0;
    std::string role;
    std::string content;
    long long   created_at = 0;
    std::string status;
    long long   message_row_id = 0;
    // ---- 宽视图字段（只 kWideFields 查出；窄视图读到的是空串/0）----
    std::string result_summary;   // 助手结果摘要（≤300 字）
    std::string tasksteps;        // 任务步骤 XML
    long long   usage_tokens = 0; // 本轮 token 消耗
    int         runstatus = 0;    // 运行状态（0 正常 / 1 运行中 / 2 已完成）

    static MessageRow fromRawRow(const db::RawRow& r);
    static std::vector<MessageRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

// 一条消息的总消耗（口径：主会话各轮 + 该消息派生的所有子 Agent）。
// 🔴 消息级 usage_tokens 的**唯一口径**（messagelist.usage_tokens 落的就是 total_tokens）。
struct MessageUsage {
    long long main_tokens = 0;     // 主会话各轮 token 合计
    long long sub_tokens = 0;      // 子 Agent token 合计
    long long failed_tokens = 0;   // 其中失败/中断的子 Agent 烧掉的 token
    long long total_tokens = 0;    // = main_tokens + sub_tokens
    double   performtk = 0.0;      // 主会话各轮与各子 Agent 的 performtk 平均（token/秒）
    long long performtk_samples = 0;  // 参与平均的样本数（各轮 + 各子 Agent）
};

// messagelist / roundlist 合并视图（日志读回用）
struct SessionLogRow {
    std::string conversation_id;
    long long   project_id = 0;
    long long   round_id = 0;
    long long   ts_ms = 0;
    std::string log_type;     // think | content | tool | mcp | other
    std::string content;
    std::string status;       // ok | error

    static SessionLogRow fromRawRow(const db::RawRow& r);
    static std::vector<SessionLogRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity