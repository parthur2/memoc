// changelist_xml.h —— changelist XML 聚合(file_write / file_edit 步 → <changelist>)
// 旧路径: src/agent/core/dialog/changelist.h(旧 arch,已删)—— 形态照旧:<filechange> + 增删行数。
// 真源在 utils 层(utils/support/file_change_tracker.*)：主会话与子 Agent 共用同一套实现。
#pragma once
#include <string>
#include <vector>

#include "../../utils/support/file_change_tracker.h"

namespace midware {

// 一条 file change(file_write / file_edit / 等会改文件的步)
using FileChangeItem = memoc::util::FileChangeItem;

// 把收集到的 items 聚成 <changelist>...</changelist> XML 串。
// **按文件唯一**:同一文件多次修改只出一行(增删行数累加,状态/大小取最后一次)。
// 空 items → 返回 "<changelist></changelist>"(占位)
std::string buildChangelistXml(const std::vector<FileChangeItem>& items);

// 是否是"会改文件"的工具(供 AgentEventHandler 收集时过滤)
// builtin: file_write / file_edit;MCP 工具若 action 是 file_* 也算
// 只读工具(file_read / file_read_* / file_dir)不算 —— 它没改文件,不该出现在变更列表里。
bool isFileMutatingAction(const std::string& action);

}  // namespace midware
