// model/entity/agent.h —— Agent 行结构（POD）+ RawRow 转换
// 对应 registry.db.agentlist 表。
#pragma once

#include <map>
#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

/// Agent 名 → agent_id 的**进程内快照**（名字 → id）。
/// 🔴 为什么需要快照：project 库的建表钩子在 DbManager 的**建库锁内**执行，
///    钩子里再去查 registry.db 会自死锁（resource deadlock would occur）。
///    ⇒ 映射必须在**锁外**预先备好，钩子里只查内存。
///    放 entity 层：它是**最早**被链接的静态库（agent_storage）⇒ 不会有链接顺序问题。
void setAgentNameMap(const std::map<std::string, long long>& names);
/// 取快照（钩子内用；无锁 ⇒ 纯只读）。
const std::map<std::string, long long>& agentNameMap();

struct AgentRow {
    long long   agent_id = 0;      ///< 自增主键（project.db 的会话/消息用它指向 Agent）
    std::string agent_name;        ///< 文件名（不含扩展名），如 default / compress
    std::string display_name;      ///< 界面显示名（yaml 的 `name:` 字段；空则回落 agent_name）
    int         is_subagent = 0;   ///< 可否作子 Agent（0 = 只能作主 Agent / 1 = 可以派子 Agent）

    static AgentRow fromRawRow(const db::RawRow& r);
    static std::vector<AgentRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity
