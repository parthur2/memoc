// db_degrade_log.h —— 写库失败的降级落盘通道（写 DB 失败 ≠ Agent 对话失败）。
// 写不进去的行落到 <logsRoot>/db/<dbname>.<projectid>.<tablename>.log（人工/脚本可回灌）。
#pragma once

#include <string>
#include <string_view>

namespace agent::storage::product::bridge {

struct StorageEvent;

// 追加一条降级记录（原因 + 载荷）到 <logsRoot>/db/<db>.<pid>.<table>.log。
// 🔴 通道自身失败也**不抛**（降级通道再炸就无处可查了）。
void appendDegradedRow(std::string_view db_name, long long project_id, std::string_view table,
                        std::string_view reason, std::string_view payload);

// 一次写库失败的标准处置：记 warn 日志 + 降级落盘。**不向上抛错**（对话照常）。
void degradeStoreWrite(const StorageEvent& ev, const std::string& route, const std::string& reason);

}  // namespace agent::storage::product::bridge
