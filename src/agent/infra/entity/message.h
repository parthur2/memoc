// infra/entity/message.h —— 通用消息结构(POD,数据层)
// 对齐新 storage::entity::message + agent::storage::MessageRow
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "infra/entity/tool_call.h"

namespace agent::infra {

enum class MessageRole {
    System,
    User,
    Assistant,
    Tool,
};

struct Message {
    long long     message_id = 0;        // 内部 rowid;0 = 尚未落库
    MessageRole   role        = MessageRole::User;
    std::string   content;              // 主文本(user/assistant)
    std::string   thinking;             // 思考内容(assistant)
    std::string   tool_call_id;         // tool 消息对应的 tool_call.id
    std::string   name;                 // tool 消息名(可选)
    std::vector<std::string> image_urls;// user 多模态
    // assistant 消息带的工具调用:回传模型时必须原样带上,
    // 否则服务端找不到 tool_call.id → 报 "tool result's tool id not found"。
    std::vector<ToolCall> tool_calls;
};

}  // namespace agent::infra