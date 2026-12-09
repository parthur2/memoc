// infra/entity/llm_config.h —— LLM 配置实体(per-session 可覆盖)
// 新架构：配置由 midware 在 chat_start 装配期灌进 ctx.llm，LlmManager.streamChat
// 只从 ctx.llm 读，不再内部硬编码。
#pragma once

#include <string>
#include <vector>

namespace agent::infra {

struct LLMConfig {
    std::string model;            // 模型标识(对外:provider/model 或裸名)
    std::string base_url;         // API 端点
    // 端点路径（拼在 base_url 后面，如 /chat/completions）；空 = 用默认的 chat/completions。
    // 由 midware 从模型库的默认端点(api_endpoints.is_default=1)解析后灌进来。
    std::string endpoint_path;
    std::string api_key;          // 鉴权 key
    std::string api_type;         // "openai_chat" / "openai_responses" / "ollama" / ...
    bool        support_vision = false;  // 是否支持图片输入
    // 采样温度(0 = 不覆盖,沿用 Request 默认 0.7)。
    // 🔴 真源 = 模型库 models.extra JSON 的 "temperature" 键；模型库没填 ⇒ 用 Request 默认。
    double      temperature = 0.0;
    // jinja 模板变量（JSON 对象文本，原样透传）。
    // 🔴 真源 = 模型库 models.extra JSON 的 "chat_template_kwargs" 键。
    //    用途 = 控制 reasoning 模型的思考强度（{"enable_thinking":false} 跳过思考）。
    //    空 = 不下发 ⇒ 服务端默认行为。
    std::string chat_template_kwargs;
    std::vector<std::string> images;     // 本轮附图绝对路径(vision 用)
    // 模型上下文限制（0 = 未知）。midware 从模型库(models.context_window / max_output)解析后灌进来
    // ⇒ agent 侧能把「模型限制」与「本轮实际占用」一起写进 roundlist.usage。
    long long   context_window = 0;      // 总上下文上限(token)
    // 单次输出上限(token) —— 真源 = 模型库 models.max_output。
    // 🔴 这个值直接作为请求的 max_tokens 下发（0 = 不下发，由服务商决定）。
    long long   max_output     = 0;
    bool valid() const { return !model.empty() && !base_url.empty() && !api_key.empty(); }
};

}  // namespace agent::infra
