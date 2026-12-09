// midware/provider_store.h —— 模型供应商 / 模型库 → 共用 SQLite 的接缝层
// src/midware 里仅三个 TU 允许直接 include storage/*.h：本文件 / session_store / registry_store。
#pragma once

#include <string>
#include <vector>

namespace midware::provider_store {

// ---------------- 数据行（纯值语义）----------------

struct ProviderRow {
    long long   id = 0;
    std::string name;                       // 内部标识（UNIQUE）；模板名 + 去重后缀
    std::string display_name;
    std::string icon;
    std::string api_type   = "openai";      // openai | anthropic
    std::string base_url;
    std::string api_key;
    std::string api_format = "chat_completions";   // chat_completions | anthropic
    int         status     = 1;
    int         sort_order = 0;
    std::string extra      = "{}";
    long long   created_at = 0;
    long long   updated_at = 0;
};

/** 新增供应商载荷：不带 id 与时间戳（由库生成） */
struct NewProvider {
    std::string name;
    std::string display_name;
    std::string icon;
    std::string api_type   = "openai";
    std::string base_url;
    std::string api_key;
    std::string api_format = "chat_completions";
    int         sort_order = 0;
    std::string extra      = "{}";
};

struct EndpointRow {
    long long   id = 0;
    long long   provider_id = 0;
    std::string path;
    std::string label;
    std::string api_type  = "openai";
    int         is_default = 0;
    int         status     = 1;
    int         sort_order = 0;
};

struct NewEndpoint {
    long long   provider_id = 0;
    std::string path;
    std::string label;
    std::string api_type   = "openai";
    int         is_default = 0;
    int         sort_order = 0;
};

struct ModelRow {
    // 🔴 mid = 模型行主键（registry.db models.mid，自增）—— 全仓「模型唯一标识」。
    //    model_id 是**字符串模型名**（发给 LLM 用），两者不可混。
    long long   mid = 0;
    long long   provider_id = 0;
    std::string model_id;                   // 🔴 字符串标识（不是行主键）
    std::string display_name;
    std::string model_type = "text";        // text|reasoning|multimodal|code|embedding；视觉 = multimodal 派生
    int         is_default = 0;
    int         status     = 1;
    long long   context_window = 0;         // 0 = 未设置 ⇒ 调用方回落默认
    long long   max_output     = 0;
    std::string pricing = "{}";
    std::string extra   = "{}";
    int         sort_order = 0;
    long long   created_at = 0;
    long long   updated_at = 0;
};

struct NewModel {
    long long   provider_id = 0;
    std::string model_id;
    std::string display_name;
    std::string model_type = "text";
    int         is_default = 0;
    long long   context_window = 0;
    long long   max_output     = 0;
    std::string pricing = "{}";
    std::string extra   = "{}";
    int         sort_order = 0;
};

// ---------------- 业务态 ----------------
// 🔴 `NotFound` / `NameTaken` / `Invalid` 是**业务态不是错误**：调用方要据它弹不同
//    提示（供应商不存在 / 标识已被占用 / 字段非法）。只有 `Error` 是内部故障。
//    把它们合并成「统一失败」会让用户分不清该去改哪一格。
enum class OpStatus { Ok, NotFound, NameTaken, Invalid, Error };

/** 业务态 → 回包 reason 字符串（与 modelcmd.js 的 M_REASON_* 逐字对齐） */
inline const char* reasonOf(OpStatus s) {
    switch (s) {
        case OpStatus::NotFound: return "not_found";
        case OpStatus::NameTaken: return "name_taken";
        case OpStatus::Invalid:   return "invalid";
        case OpStatus::Error:     return "error";
        default:                  return "";
    }
}

// ---------------- 生命周期 ----------------

// 惰性打开共用 storage（内部复用 registry_store::ensureOpen 的幂等 open）。
bool ensureOpen(std::string* err);

// ---------------- 供应商 CRUD ----------------

std::vector<ProviderRow> listProviders();

// 新增供应商；p 为载荷，out 回填新行，err 回填失败原因。
// name 撞 UNIQUE 返回 NameTaken（不覆写，前端据此提示「该标识已被占用」）；display_name 空则回落 name。
OpStatus saveProvider(const NewProvider& p, ProviderRow* out, std::string* err);

// 更新供应商：一律全量覆盖（表单整张提交），与 memochat 的 provider_update 语义一致。
// p 为载荷，out 回填更新后的行，err 回填失败原因；name 是否改名由调用方决定。
OpStatus updateProvider(long long id, const NewProvider& p, ProviderRow* out, std::string* err);

/** 删除供应商：级联删它的 api_endpoints 与 models（靠 FK ON DELETE CASCADE）。 */
OpStatus deleteProvider(long long id, std::string* err);

// ---------------- 端点 CRUD ----------------

/** provider_id <= 0 = 全部。 */
std::vector<EndpointRow> listEndpoints(long long provider_id);

/** UPSERT：`(provider_id, path)` 唯一；已存在则更新 label / api_type / is_default。 */
OpStatus saveEndpoint(const NewEndpoint& e, EndpointRow* out, std::string* err);

OpStatus deleteEndpoint(long long id, std::string* err);

// ---------------- 模型 CRUD ----------------

/** provider_id <= 0 = 全部（model_list_all 走这条）。 */
std::vector<ModelRow> listModels(long long provider_id);

// 新增 / 更新模型：以 (provider_id, model_id) 为唯一键 UPSERT，原地更新、不换行 mid。
// 必须原地更新：会话里存的是 models.mid，换了 mid 老会话全部解析不到模型、运行时报错。
// is_default=1 时把全库其它模型的 is_default 清 0（全库仅 1 行为 1）。
OpStatus saveModel(const NewModel& m, ModelRow* out, std::string* err);

OpStatus deleteModel(long long mid, std::string* err);

// 按主键批量删（一次调用一次写库）；返回实际删除条数，err 回填失败原因。
int deleteModelsByIds(const std::vector<long long>& mids, std::string* err);

// ---------------- 模型公共读取（**以 mid = 自增 id 为唯一标识**）----------------
// 🔴 强规则（2026-10-24 用户定）：除「设置/配置写入」路径外，任何模块持有、传递、
//    存储、展示模型，**一律用 mid**（registry.db models.mid，自增）。
//    `model_id` 是**字符串模型名**（发给 LLM 的那个名字），只允许出现在两处：
//    ① 真正组装 LLM 请求时由 mid 解析出来的模型名；② 设置界面保存模型时。
//    跨供应商可能有同名 model_id ⇒ 用它当主键会认错行 ⇒ 一律走 mid。

// 取整行信息（mid → 全字段）；找不到返回 false。
bool getModelInfo(long long mid, ModelRow* out, std::string* err = nullptr);
// 取「发给 LLM 的模型名」（= models.model_id 字符串）—— 只在组装请求那一层调用。
std::string getModelName(long long mid, std::string* err = nullptr);
// 取展示名（display_name，空则回落 model_id）—— UI 显示统一走它。
std::string getModelDisplayName(long long mid, std::string* err = nullptr);
// 反查：字符串 model_id → mid（**仅设置/兼容路径**；跨供应商重名时取默认那条）。
long long findMidByModelName(const std::string& modelName, std::string* err = nullptr);

// ---------------- 聊天模型解析（对话页的模型下拉用）----------------

/** 解析结果：一组**可直接灌进 LLMLoopConfig** 的纯值字段（不暴露 storage 类型）。 */
struct ChatModelParams {
    std::string model_id;                    // 原样回传（调用方用于回显 / 日志）
    std::string base_url;                    // 供应商 base_url（如 https://api.deepseek.com/v1）
    // 聊天端点路径（该供应商 api_endpoints 里 is_default=1 那条，如 /chat/completions）。
    // 空串 = 供应商没配默认端点 ⇒ 调用方回退旧行为（base_url + /chat/completions）。
    std::string endpoint_path;
    std::string api_key;
    std::string api_type = "openai";
    int         support_vision = 0;          // 视觉 = model_type=='multimodal' 派生（不存列），请求组装层据此决定 image_url 分片
    // 模型上下文限制（models.context_window / models.max_output；0 = 模型库未填 ⇒ 未知）。
    // 随 LLMConfig 灌进 ctx ⇒ agent 侧能把它写进 roundlist.usage（模型的限制 vs 本轮实际）。
    long long   context_window = 0;
    long long   max_output     = 0;
    // 采样温度（真源 = models.extra JSON 的 "temperature" 键；0 = 模型库没配 ⇒ 用默认 0.7）。
    double      temperature    = 0.0;
    // jinja 模板变量（真源 = models.extra JSON 的 "chat_template_kwargs" 键；空 = 没配 ⇒ 不下发）。
    // 用途 = 控制 reasoning 模型的思考强度（{"enable_thinking":false} 跳过思考）。
    std::string chat_template_kwargs;
};

// 按字符串标识解析可用的聊天模型，连同供应商的 base_url / api_key / api_type 一起回填 out。
// 不按 category 过滤，但要求 status != 0；同名模型优先 is_default=1，其次 sort_order / id 最小。
// 找不到返回 NotFound，调用方回落 registry.db 的全局默认模型，绝不把空串当模型名发出。
// ⚠️ 这是**字符串入口**，只允许用于「设置/兼容路径」；对话链路请用 resolveChatModelByMid。
OpStatus resolveChatModel(const std::string& model_id, ChatModelParams* out, std::string* err);

// 按 mid（自增 id）解析聊天模型 —— 对话链路的唯一入口（拿到的是「那一条模型行」）。
OpStatus resolveChatModelByMid(long long mid, ChatModelParams* out, std::string* err);

} // namespace midware::provider_store
