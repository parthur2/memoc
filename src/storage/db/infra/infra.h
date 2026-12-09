// storage/db/infra/infra.h —— 基础设施公共：跨平台时间工具 + 错误消息辅助
// db 层最基础头，仅依赖 sqlite3.h 与标准库。
#pragma once

#include <string>

#include <sqlite3.h>

namespace agent::storage::db::infra {

// 当前 epoch 毫秒（UTC）。Windows 走 GetSystemTimeAsFileTime，Linux 走 chrono。
long long nowMs();

// SQLite 错误消息（拼接上下文 + db 错误）。db 为 nullptr 返回 "sqlite: no connection"。
std::string errOf(sqlite3* db, const char* what);

}  // namespace agent::storage::db::infra