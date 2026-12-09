// model/entity/op_log.h —— 运行日志行结构
// 对应 project.db.oplogs 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

struct OpLogRow {
    long long   oplog_id = 0;   // oplogs.oplog_id（项目内全局自增 PK）
    long long   project_id = 0;
    long long   conv_id = 0;    // 所属会话（= conversationlist.conv_id）
    long long   msg_id = 0;     // 所属消息（= messagelist.msg_id；0 = 本轮无消息）
    long long   roundid = 0;    // 所属轮次（= roundlist.round_id）
    std::string logtype;     // info/warn/error/other
    std::string content;
    long long   createtime = 0;

    static OpLogRow fromRawRow(const db::RawRow& r);
    static std::vector<OpLogRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity