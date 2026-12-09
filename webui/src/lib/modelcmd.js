// modelcmd.js —— 模型管理命令 / 字段常量的 **JS 侧唯一词表**
// 🔴 与本文件逐字对齐的 C++ 真源 = src/uipc/model_cmd.h。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const M_CMD_PROVIDER_LIST = 'provider_list'
export const M_CMD_PROVIDER_SAVE = 'provider_save'
export const M_CMD_PROVIDER_UPDATE = 'provider_update'
export const M_CMD_PROVIDER_DELETE = 'provider_delete'

export const M_CMD_ENDPOINT_LIST = 'endpoint_list'
export const M_CMD_ENDPOINT_SAVE = 'endpoint_save'
export const M_CMD_ENDPOINT_DELETE = 'endpoint_delete'

export const M_CMD_MODEL_LIST = 'model_list'
export const M_CMD_MODEL_LIST_ALL = 'model_list_all'
export const M_CMD_MODEL_SAVE = 'model_save'
export const M_CMD_MODEL_DELETE = 'model_delete'
export const M_CMD_MODEL_DELETE_BY_IDS = 'model_delete_by_ids'

export const M_CMD_FETCH_MODELS = 'llm_fetch_models'
// 真发一条最小 chat 请求做连通性测试（不用 models 端点 —— 很多供应商不开放它）
export const M_CMD_TEST_CHAT = 'llm_test_chat'

// ---------- 入参字段名 ----------
export const M_F_ID = 'id'
export const M_F_IDS = 'ids'
// 🔴 模型行主键（models.mid）—— 与 provider/endpoint 的 `id` 不是一回事。
export const M_F_MID = 'mid'
export const M_F_MIDS = 'mids'
export const M_F_PROVIDER_ID = 'provider_id'
export const M_F_PROVIDER = 'provider'
export const M_F_ENDPOINT = 'endpoint'
export const M_F_MODEL = 'model'
export const M_F_API_KEY = 'api_key'

// ---------- 行字段 ----------
// 🔴 模型行主键叫 `mid`（整数）；字符串模型名叫 `model_id`。两者**不要混**。
export const M_F_NAME = 'name'
export const M_F_DISPLAY_NAME = 'display_name'
export const M_F_ICON = 'icon'
export const M_F_API_TYPE = 'api_type'
export const M_F_BASE_URL = 'base_url'
export const M_F_API_FORMAT = 'api_format'
export const M_F_STATUS = 'status'
export const M_F_SORT_ORDER = 'sort_order'
export const M_F_EXTRA = 'extra'
export const M_F_CREATED_AT = 'created_at'
export const M_F_UPDATED_AT = 'updated_at'

// 端点行
export const M_F_PATH = 'path'
export const M_F_LABEL = 'label'

// 🔴 两个常量**值相同**（都是 'is_default'），但分属两张表：
//    `M_F_IS_DEFAULT`       → api_endpoints.is_default（默认端点，**同一供应商内**唯一）
//    `M_F_IS_DEFAULT_MODEL` → models.is_default（全局默认模型，**全库唯一**：models 表只允许 1 行 =1）
//    刻意留两个名字：字段名撞车不代表语义相同，将来改名不会误伤另一张表。
//    全局唯一由后端保证（RegistryDb::saveModel 置默认时清全库 + ux_models_default 部分唯一索引）。
export const M_F_IS_DEFAULT = 'is_default'
export const M_F_IS_DEFAULT_MODEL = 'is_default'

// 模型行
// v4（2026-10-15，用户拍板）：M_F_CATEGORY / M_F_SUPPORT_* 四常量已整体删除 ——
//   模型全列表（不分类）、流式/工具/think 恒开、视觉 = model_type==='multimodal' 派生。
//   与 src/uipc/model_cmd.h 同步删除；旧键后端一律不读。
export const M_F_MODEL_ID = 'model_id'      // 🔴 字符串模型名（发给 LLM 用），不是行主键
// 🔴 chat_start 第 3 参 JSON 的「本轮使用的模型行主键」字段名（= models.mid，整数）。
// 与 src/uipc/model_cmd.h 的 kMFModelRef 逐字对齐。**不是** M_F_MODEL_ID（那是字符串名）。
export const M_F_MODEL_REF = 'model_ref'
// 🔴 v1.15.3：chat_start 第 3 参 JSON 的「本会话所属项目」字段名（整数）。
// 与 src/uipc/model_cmd.h 的 kMFProjectId 逐字对齐。用途见 ./bridge.js::chatStartExtra。
export const M_F_PROJECT_ID = 'project_id'
export const M_F_MODEL_TYPE = 'model_type'
export const M_F_CONTEXT_WINDOW = 'context_window'
export const M_F_MAX_OUTPUT = 'max_output'
export const M_F_PRICING = 'pricing'

// ---------- 回包字段名 ----------
export const M_F_PROVIDERS = 'providers'
export const M_F_ENDPOINTS = 'endpoints'
export const M_F_MODELS = 'models'
export const M_F_DELETED = 'deleted'   // `model_delete_by_ids` 的实际删除条数

// 下拉的默认值：库里 `is_default === 1` 的第一条（全库唯一）；没有 ⇒ 列表第一条；列表为空 ⇒
// **不下发 model 字段**（后端回落模型库里的全局默认模型；🔴 v1.14.0 settings.json 已删除）。
// 🔴 为什么「没有默认」时不能下发空串：空串会被当成「显式指定了一个叫 '' 的模型」，
//    与「没指定」是两回事，后端无法区分 ⇒ 只能整个字段缺席。

// ---------- 业务态 reason ----------
export const M_REASON_NOT_FOUND = 'not_found'
export const M_REASON_NAME_TAKEN = 'name_taken'
export const M_REASON_INVALID = 'invalid'
export const M_REASON_FETCH_FAILED = 'fetch_failed'
