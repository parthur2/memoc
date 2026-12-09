// midware/_util/midware_session_tree.h —— 会话树（Z2「日志」页层级视图）的数据结构。
// 库里是三级结构：messagelist（消息）→ roundlist（轮次）→ toolcalls（该轮工具调用），外加 oplogs。
// 2026-10-25(B1a)：结构体真源迁到 model 层读模型，本文件只留类型别名（调用方签名不变）。
#pragma once

#include "storage/model/read_model/tree_read_model.h"

namespace midware {

using SessionTreeMessage = agent::storage::model::SessionTreeMessage;
using SessionTreeRound   = agent::storage::model::SessionTreeRound;
using SessionTreeTool    = agent::storage::model::SessionTreeTool;
using SessionTreeEvent   = agent::storage::model::SessionTreeEvent;
using SessionTree        = agent::storage::model::SessionTree;

}  // namespace midware
