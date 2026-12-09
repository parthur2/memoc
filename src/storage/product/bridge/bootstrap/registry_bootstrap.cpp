// product/bridge/bootstrap/registry_bootstrap.cpp —— Bootstrap 实现
// 顺序固定: 1) ensureProject → pid 2) providers() 选 is_default=1 的 model
// 3) configs().getInt(...) 灌 ctx + 缓存；任一步失败:*err 非空,ctx 保持原状。
#include "storage/product/bridge/bootstrap/registry_bootstrap.h"

#include "infra/entity/context.h"

#include "storage/model/entity/config.h"
#include "storage/product/bridge/config_provider.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/bridge/web_config_loader.h"
#include "storage/product/bridge/tool_config_loader.h"
#include "storage/product/register/config/config_store.h"

#include "support/url_util.h"   // memoc::util::llmChatEndpointPath（端点路径去重）
#include "support/warn_log.h"   // memoc::util::logWarn（CEF 无关的落盘通道）
#include "support/model_extra.h"  // agent::model_extra::temperature / chatTemplateKwargs（models.extra 解析唯一口径）

namespace agent::storage::product::bridge {

namespace {

// 选中的模型与 provider 连接信息（供 ctx.llm 回填）。
struct ModelPick {
    std::string model_name;
    std::string base_url;
    std::string api_key;
    // 端点路径（该 provider 的默认端点 api_endpoints.is_default=1，已做版本段去重）；空 = 回退 /chat/completions。
    std::string endpoint_path;
    long long   context_window = 0;
    long long   max_output = 0;
    // 🔴 模型级采样参数（真源 = models.extra 的 JSON）。空 = 没配 = 不覆盖。
    //    chat_template_kwargs = jinja 模板变量（控制 reasoning 模型的思考强度）；
    //    temperature = 采样温度。
    //    🔴 这两个字段**以前漏在这里** ⇒ CLI / Bootstrap 这条装配路径拿不到
    //    ⇒ reasoning 模型（Qwen3 等）在 CLI 下照样按模板默认 `reasoning_effort=xhigh`
    //    烧几千 token 思考（实测一次请求 39 秒、内部压缩 253 秒）。
    double      temperature = 0.0;
    std::string chat_template_kwargs;
};

// 该 provider 的默认聊天端点路径（is_default=1 那条）；空 = 没配 / 不是 chat/completions。
std::string defaultEndpointPath(agent::storage::Storage& st, long long provider_id,
                                const std::string& base_url) {
    std::string def_path;
    for (const auto& e : st.providers().listEndpoints(provider_id)) {
        if (e.is_default != 1) continue;
        def_path = e.path;
        break;
    }
    const std::string path = memoc::util::llmChatEndpointPath(def_path, base_url);
    if (!def_path.empty() && path.empty()) {
        memoc::util::logWarn("provider 默认端点不是 chat/completions（运行时只实现了 openai chat），"
                             "聊天回退 /chat/completions：" + def_path);
    }
    return path;
}

bool ensureAgentConfigTable(std::string* err) {
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return false; }
    return st.configs().ensureSchema(err);
}

// find the model whose mid == mid across providers; fill provider connection info + model limits
bool findModelByMid(agent::storage::Storage& st,
                    const std::vector<agent::storage::model::entity::ProviderRow>& providers,
                    long long mid, ModelPick* pick) {
    for (const auto& p : providers) {
        auto models = st.providers().listModels(p.id);
        for (const auto& m : models) {
            if (m.mid != mid) continue;
            pick->model_name = m.model_id;
            if (pick->base_url.empty()) pick->base_url = p.base_url;
            if (pick->api_key.empty())  pick->api_key  = p.api_key;
            pick->endpoint_path = defaultEndpointPath(st, p.id, p.base_url);
            pick->context_window = m.context_window;
            pick->max_output = m.max_output;
            pick->temperature = agent::model_extra::temperature(m.extra);
            pick->chat_template_kwargs = agent::model_extra::chatTemplateKwargs(m.extra);
            return true;
        }
    }
    return false;
}

// 选默认 model(跨 provider)
// pick the provider's default model (is_default = 1) across providers
bool findDefaultModel(agent::storage::Storage& st,
                      const std::vector<agent::storage::model::entity::ProviderRow>& providers,
                      ModelPick* pick) {
    for (const auto& p : providers) {
        auto models = st.providers().listModels(p.id);
        for (const auto& m : models) {
            if (!m.is_default) continue;
            pick->model_name = m.model_id;
            if (pick->base_url.empty()) pick->base_url = p.base_url;
            if (pick->api_key.empty())  pick->api_key  = p.api_key;
            pick->endpoint_path = defaultEndpointPath(st, p.id, p.base_url);
            pick->context_window = m.context_window;
            pick->max_output = m.max_output;
            pick->temperature = agent::model_extra::temperature(m.extra);
            pick->chat_template_kwargs = agent::model_extra::chatTemplateKwargs(m.extra);
            return true;
        }
    }
    return false;
}

// opt 优先;空值才用 registry 的 provider 默认值填充
// 模型上下文限制（models.context_window / max_output）—— 随 ctx.llm 进 agent， 供 roundlist.usage 记「模型限制」（0 = 模型库未填 = 未知）。
void pickModel(agent::storage::Storage& st, const BootstrapOptions& opt, ModelPick* pick) {
    auto providers = st.providers().listProviders();
    long long use_pid = opt.provider_id;
    long long use_mid = opt.mid;
    pick->base_url = opt.base_url;
    pick->api_key = opt.api_key;
    pick->model_name = opt.model_name;
    if (pick->model_name.empty() && use_mid > 0) {
        findModelByMid(st, providers, use_mid, pick);
    } else if (pick->model_name.empty()) {
        findDefaultModel(st, providers, pick);
    }
}

// 1) ensureProject(cwd → pid)
bool ensureProject_(agent::storage::Storage& st, const BootstrapOptions& opt,
                   agent::infra::AgentContext* ctx, std::string* err) {
    std::string e;
    long long pid = st.projects().ensureProject(opt.ws_id, opt.cwd, opt.display_name, &e);
    if (pid <= 0) { if (err) *err = "ensureProject: " + e; return false; }
    ctx->project_id = pid;
    return true;
}

// 2) 默认 model(优先 opt.mid,否则 is_default=1)
// 始终写回 ctx(即使 model 为空,base_url/api_key 仍能 opt 兜底)
// 不致命:env / ctx.llm 后续可注入
void applyModel_(agent::storage::Storage& st, const BootstrapOptions& opt,
                  agent::infra::AgentContext* ctx, std::string* err) {
    std::string api_type = opt.api_type.empty() ? "openai_chat" : opt.api_type;
    ModelPick pick;
    pickModel(st, opt, &pick);
    if (!pick.model_name.empty()) ctx->llm.model = pick.model_name;
    if (!pick.base_url.empty())   ctx->llm.base_url = pick.base_url;
    if (!pick.api_key.empty())    ctx->llm.api_key  = pick.api_key;
    // 端点路径（供应商默认端点）：空 = 没配 ⇒ 运行时回退 /chat/completions。
    ctx->llm.endpoint_path = pick.endpoint_path;
    ctx->llm.api_type = api_type;
    ctx->llm.context_window = pick.context_window;
    ctx->llm.max_output = pick.max_output;
    // 🔴 模型级采样参数（models.extra）：温度 + jinja 模板变量（思考强度控制）。
    //    🔴 这两个以前漏灌 ⇒ CLI / Bootstrap 路径拿不到 ⇒ reasoning 模型在 CLI 下
    //    照样烧几千 token 思考。0 / 空 = 没配 = 不覆盖（服务端默认行为不变）。
    if (pick.temperature > 0.0) ctx->llm.temperature = pick.temperature;
    ctx->llm.chat_template_kwargs = pick.chat_template_kwargs;
    if (pick.model_name.empty() && (opt.base_url.empty() || opt.api_key.empty())) {
        if (err) *err = "no default model found and no opt.base_url/api_key provided";
    }
}

// 3) agent_config 注入 ctx.ConfigProvider 缓存
// 不致命:后续 getInt 会拿默认值
// 把缓存值回填 ctx 已知字段
void injectAgentConfig_(const BootstrapOptions& opt, agent::infra::AgentContext* ctx,
                         std::string* err) {
    std::string e;
    if (!ensureAgentConfigTable(&e)) {
        if (err) *err = "ensureSchema: " + e;
    }
    ConfigProvider& cp = ConfigProvider::instance();
    cp.reset(BootstrapOptions{opt});
    cp.cacheInt("agent.round", "max_rounds", opt.max_rounds);
    cp.cacheInt("agent.round", "max_steps_per_round", opt.max_steps);
    cp.cacheInt("agent.guard", "min_section_chars", opt.guard_min_chars);
    cp.cacheStr("prompt", "template_path", opt.prompt_template_path);
    ctx->llm.model = cp.getStr("llm", "default_model",
                               ctx->llm.model.empty() ? std::string("") : ctx->llm.model);
}

// 4) 网络工具配置（agent.tool.web.*）：CLI 与桌面端共用同一个读取点。
// 4b) 工具结果信封配置（agent.tool.result.*）：CLI 与桌面端共用同一个读取点。
void injectToolConfig_(agent::infra::AgentContext* ctx) {
    {
        agent::infra::WebConfig web;
        std::string werr;
        if (loadWebSearchConfig(&web, &werr)) ctx->web = web;
    }

    // 4b) 工具结果信封配置（agent.tool.result.*）：CLI 与桌面端共用同一个读取点。
    {
        std::string eerr;
        loadToolConfig(ctx, &eerr);
    }
}

// 5) 会话(若 opt.session_rowid>0 用它,否则建新会话)
// 简单策略:用 conv_id 的 hash 作 rowid 兜底(真实 rowid 由 midware 后续从 createSession 拿到)
void applySessionId_(const BootstrapOptions& opt, agent::infra::AgentContext* ctx) {
    if (opt.session_rowid > 0) {
        ctx->conversation_id = opt.session_rowid;
    } else if (!opt.conv_id.empty()) {
        ctx->conversation_id = static_cast<long long>(
            std::hash<std::string>{}(opt.conv_id) & 0x7FFFFFFFFFFFFFFFLL);
    }
}

}  // namespace

bool Bootstrap(const BootstrapOptions& opt,
               agent::infra::AgentContext* ctx,
               std::string* err) {
    if (!ctx) { if (err) *err = "ctx null"; return false; }
    auto& st = agent::storage::Storage::instance();
    if (!st.ok()) { if (err) *err = "storage not open"; return false; }
    if (!ensureProject_(st, opt, ctx, err)) return false;
    applyModel_(st, opt, ctx, err);
    injectAgentConfig_(opt, ctx, err);
    injectToolConfig_(ctx);
    applySessionId_(opt, ctx);
    return true;
}

}  // namespace agent::storage::product::bridge
