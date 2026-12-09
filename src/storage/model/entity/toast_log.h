// model/entity/toast_log.h —— 提示/事件日志行结构（POD）+ RawRow 转换
// 对应 registry.db.toast_log 表。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

/// 一条提示/事件日志行（registry.db.toast_log）。
/// 🔴 这张表是「界面提示的唯一去处」：前端 toast 文案、渲染进程崩溃/恢复事件都落这里。
struct ToastLogRow {
    long long   id = 0;         ///< 自增主键
    long long   ts = 0;         ///< 落库时刻（毫秒）
    std::string source;         ///< 来源：ui（前端 toast）/ render（渲染进程）/ cli
    std::string category;       ///< 分类：toast / render_crash / render_recover
    std::string level;          ///< 级别：info / warn / error
    std::string message;        ///< 提示正文（原样存，不改写）
    std::string extra;          ///< 附加信息（JSON 文本；空 = 无）

    static ToastLogRow fromRawRow(const db::RawRow& r);
    static std::vector<ToastLogRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity
