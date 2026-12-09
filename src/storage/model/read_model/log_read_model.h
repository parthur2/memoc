// model/read_model/log_read_model.h —— 会话日志统一流（跨表读模型）
// 一条会话的日志 = oplogs + toolcalls + roundlist(think/content) 三源合并成一条有序流。
// 跨表 ⇒ 属 model 层的「读模型」（SQL 拼装归 model 层，业务口径归 product 层）。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"

namespace agent::storage::model {

// 统一日志流的一行。
// log_type: think | content | tool | <oplogs.logtype 原值：info|warn|error>
// status  : ok | error | loop | aborted | …
struct SessionLogRow {
    long long   project_id = 0;
    std::string conversation_id;
    long long   round_id = 0;      // 会话累计轮号（= toolcalls.roundid = roundlist.round_no）
    long long   ts_ms = 0;
    std::string log_type;
    std::string content;
    std::string status;
    std::string tool_name;         // 仅 tool 行
    std::string tool_input;        // 仅 tool 行（入参 JSON）
    long long   tool_ms = 0;       // 仅 tool 行（耗时）
    std::string file_changes;      // 仅 tool 行（本轮变更清单 XML）
    std::string errormsg;          // 仅 tool 行（失败原因）
    long long   toolcall_id = 0;   // 仅 tool 行（toolcalls.toolcall_id；父子关联键：调度工具 → 子 Agent）
    std::string tag;             // 仅 tool 行（toolcalls.tag；去重标签：与实时事件同一个标签）
};

class LogReadModel {
private:
    friend class ProjectModels;
    explicit LogReadModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    // 取会话的统一日志流。types = log_type 白名单（空 = 全部）；max <= 0 = 不限。
    // 返回**升序**（ts_ms, src, seq）—— SQL 取最近 max 行后回正。
    std::vector<SessionLogRow> listSessionLogs(long long pid, const std::string& conv_id,
                                                const std::vector<std::string>& types,
                                                int max, std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
};

}  // namespace agent::storage::model
