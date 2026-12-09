// product/bridge/bootstrap/bootstrap_options.h —— BootstrapOptions 与 AgentContext 装配参数
// midware 启动期一次性装配 AgentContext;业务方不直读 ConfigStore,统一走 ctx。
#pragma once

#include <string>

namespace agent::storage::product::bridge {

struct BootstrapOptions {
    // ---- 工作区 / 项目 ----
    long long   ws_id           = 1;            // 默认 ws = 1
    std::string workspace_name  = "default";    // 工作区名
    std::string cwd;                            // 项目工作目录(绝对路径)
    std::string display_name;                   // 项目显示名

    // ---- 会话 ----
    std::string conv_id;                        // 会话 UUID / CEF wid_local
    long long   session_rowid   = 0;            // conversationlist.rowid(若已建)

    // ---- 模型(provider / endpoint / model)----
    long long   mid             = 0;            // registry.db.models.mid（模型行主键）
    long long   provider_id     = 0;            // registry.db.providers.id
    std::string model_name;                     // 直接给 model 名(优先于 mid 查 registry)
    std::string base_url;
    std::string api_key;
    std::string api_type        = "openai_chat";

    // ---- agent_config / base_config 注入 key(可选,空 = 不读)----
    int         max_rounds      = 500;           // agent.round.max_rounds
    int         max_steps       = 8;             // agent.round.max_steps_per_round
    int         guard_min_chars = 256;           // agent.guard.min_section_chars
    std::string prompt_template_path = "scheduler.yaml";  // 提示词模板路径(相对)
};

}  // namespace agent::storage::product::bridge
