// uipc/model_cmd.h —— 模型管理（供应商 Provider / 模型 Model）的 **C++ 侧唯一词表**
// 命令名与字段名与 webui/src/lib/modelcmd.js 逐字对齐，改一端必须同改另一端。
#pragma once

namespace agent::uipc {

// ---------- 命令名（12 条）----------
inline constexpr const char* kMCmdProviderList    = "provider_list";
inline constexpr const char* kMCmdProviderSave     = "provider_save";
inline constexpr const char* kMCmdProviderUpdate   = "provider_update";
inline constexpr const char* kMCmdProviderDelete   = "provider_delete";

inline constexpr const char* kMCmdEndpointList     = "endpoint_list";
inline constexpr const char* kMCmdEndpointSave     = "endpoint_save";
inline constexpr const char* kMCmdEndpointDelete   = "endpoint_delete";

inline constexpr const char* kMCmdModelList        = "model_list";
inline constexpr const char* kMCmdModelListAll     = "model_list_all";
inline constexpr const char* kMCmdModelSave        = "model_save";
inline constexpr const char* kMCmdModelDelete      = "model_delete";
inline constexpr const char* kMCmdModelDeleteByIds = "model_delete_by_ids";

// `llm_fetch_models`：从供应商 API 拉取可用模型 id 列表。
//   endpoint 为完整聊天端点 URL（不是 base_url），后端据此推断 /models 地址；api_key 为供应商密钥。
//   响应按 OpenAI 兼容格式解析；失败 ⇒ ok:false + reason=`fetch_failed` + msg。
inline constexpr const char* kMCmdFetchModels       = "llm_fetch_models";

// `llm_test_chat`：真发一条最小 chat 请求做连通性测试。
//   endpoint 为完整聊天端点 URL；api_key 为密钥；api_type 为 openai|anthropic（决定请求体形状）；model 为模型名。
//   按 http_status 判定：2xx 通；400/422 端点与 key 对但参数被拒；401/403 鉴权失败；404 路径不存在；0 网络未连上。
inline constexpr const char* kMCmdTestChat          = "llm_test_chat";

// ---------- 入参字段名 ----------
inline constexpr const char* kMFId         = "id";
inline constexpr const char* kMFIds        = "ids";
inline constexpr const char* kMFProviderId = "provider_id";
inline constexpr const char* kMFProvider   = "provider";
inline constexpr const char* kMFEndpoint   = "endpoint";   // provider_save 内嵌 / llm_fetch_models 顶层
inline constexpr const char* kMFModel      = "model";
inline constexpr const char* kMFApiKey     = "api_key";

// ---------- Provider 行字段 ----------
inline constexpr const char* kMFName        = "name";          // 内部标识（UNIQUE）
inline constexpr const char* kMFDisplayName = "display_name";
inline constexpr const char* kMFIcon        = "icon";
inline constexpr const char* kMFApiType     = "api_type";      // openai | anthropic
inline constexpr const char* kMFBaseUrl     = "base_url";
inline constexpr const char* kMFApiFormat   = "api_format";  // chat_completions | anthropic
inline constexpr const char* kMFStatus      = "status";
inline constexpr const char* kMFSortOrder   = "sort_order";
inline constexpr const char* kMFExtra       = "extra";
inline constexpr const char* kMFCreatedAt   = "created_at";
inline constexpr const char* kMFUpdatedAt   = "updated_at";

// ---------- Endpoint 行字段 ----------
inline constexpr const char* kMFPath       = "path";
inline constexpr const char* kMFLabel      = "label";
inline constexpr const char* kMFIsDefault  = "is_default";

// ---------- Model 行字段 ----------
// 注：`is_default` 在 endpoints / models 两张表里同名同义，只定义一份 `kMFIsDefault`（见 Endpoint 段）。
// 🔴 `model_id` 是**字符串模型名**（如 'gpt-4o'，发给 LLM 用），不是行主键。
//    模型行主键叫 `mid`（registry.db models.mid，自增）—— 全仓「模型唯一标识」。
//    `kMFId`/`kMFIds` 是 provider / endpoint 两表共用的主键字段名，**模型不用它们**。
inline constexpr const char* kMFModelId          = "model_id";
inline constexpr const char* kMFMid              = "mid";     // 模型行主键（models.mid）
inline constexpr const char* kMFMids             = "mids";    // 模型行主键数组（批量删除）
// chat_start 第 3 参 JSON 的「本轮使用的模型行主键」字段名（= models.mid，整数）。
// 🔴 与 kMFModelId（字符串模型名）**不是一回事**，别混。
inline constexpr const char* kMFModelRef         = "model_ref";
// chat_start 第 3 参 JSON 的「本会话所属项目」字段名：前端 Composer 项目下拉选中的 project_id（整数）。
// 用于装配期覆盖工作目录（提示词 {project_block} 与文件/Shell 工具的 cd 锚点）。
inline constexpr const char* kMFProjectId        = "project_id";
// chat_start 第 3 参 JSON 的「本次消费掉的队列行 id」字段名（number[]；后端在 run 起来后删这些行）。
inline constexpr const char* kMFQueueIds         = "queue_ids";
// chat_start 第 3 参 JSON 的「用户插入的补充信息」字段名（string；并入本轮上下文 + 落 roundlist.insert_msg）。
inline constexpr const char* kMFInsertMsg        = "insert_msg";
inline constexpr const char* kMFModelType         = "model_type";       // text|reasoning|multimodal|code|embedding
inline constexpr const char* kMFContextWindow     = "context_window";
inline constexpr const char* kMFMaxOutput        = "max_output";
inline constexpr const char* kMFPricing          = "pricing";

// ---------- 回包字段名 ----------
inline constexpr const char* kMFProviders = "providers";
inline constexpr const char* kMFEndpoints = "endpoints";
inline constexpr const char* kMFModels    = "models";
// `model_delete_by_ids` 的回包字段：实际删除条数
inline constexpr const char* kMFDeleted    = "deleted";

// 下拉的默认值：库里 `is_default == 1` 的第一条（全库唯一）；没有 ⇒ 列表第一条；列表为空 ⇒ 不下发 model 字段。
// 列表为空时后端回落模型库里的全局默认模型；不能下发空串，否则会被当成「显式指定了一个叫 '' 的模型」，
// 与「没指定」无法区分 ⇒ 只能整个字段缺席。

// ---------- 业务态 reason（ok:false 时带）----------
inline constexpr const char* kMReasonNotFound     = "not_found";
inline constexpr const char* kMReasonNameTaken     = "name_taken";
inline constexpr const char* kMReasonInvalid       = "invalid";
inline constexpr const char* kMReasonFetchFailed   = "fetch_failed";

} // namespace agent::uipc
