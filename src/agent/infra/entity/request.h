// infra/entity/request.h —— LLM 请求结构(发给 provider 的请求体抽象)
#pragma once

#include <string>
#include <vector>

#include "infra/entity/message.h"
#include "infra/entity/tool_def.h"

namespace agent::infra {

struct Request {
    std::string                 model;        // 模型名
    std::vector<Message>        messages;     // 历史消息
    std::vector<ToolDef>        tools;        // 工具 schema 列表
    double                      temperature = 0.7;
    int                         max_tokens  = 0;
    bool                        stream      = true;
    std::string                 system_prompt;  // 可选 system prompt 覆盖
    // 🔴 jinja 模板变量（JSON 对象文本，原样透传给服务端）。
    //    用途 = 控制 reasoning 模型的思考强度：llama.cpp 的 Qwen3 模板里
    //    `reasoning_effort|default('xhigh')` ⇒ **默认最高强度思考**，
    //    一次请求能烧掉几千 token 的 reasoning_content（真 LLM 实测思考 78 秒），
    //    直接把请求顶爆服务端上下文 ⇒ 「模型什么都没干」。
    //    配 {"enable_thinking": false} 可整段跳过思考；
    //    配 {"reasoning_effort": "low"} 只降强度。
    //    空 = 不下发 ⇒ 服务端默认行为（保持旧行为不变）。
    std::string                 chat_template_kwargs;
};

}  // namespace agent::infra