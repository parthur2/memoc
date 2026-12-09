// providerApi.js — 模型库（供应商 / 端点 / 模型）13 条命令的前端封装
// 🔴 返回口径（与 projects/commandsBase.js 一致）：**ok:false 不 throw**，原样返回。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md

import { bridgeAvailable, callGlobalBridge } from './bridge'
import {
  M_CMD_PROVIDER_LIST, M_CMD_PROVIDER_SAVE, M_CMD_PROVIDER_UPDATE, M_CMD_PROVIDER_DELETE,
  M_CMD_ENDPOINT_LIST, M_CMD_ENDPOINT_SAVE, M_CMD_ENDPOINT_DELETE,
  M_CMD_MODEL_LIST, M_CMD_MODEL_LIST_ALL, M_CMD_MODEL_SAVE, M_CMD_MODEL_DELETE,
  M_CMD_MODEL_DELETE_BY_IDS, M_CMD_FETCH_MODELS, M_CMD_TEST_CHAT,
  M_F_ID, M_F_IDS, M_F_MID, M_F_MIDS, M_F_PROVIDER_ID, M_F_PROVIDER, M_F_ENDPOINT, M_F_MODEL, M_F_API_KEY,
  M_F_PROVIDERS, M_F_ENDPOINTS, M_F_MODELS,
  M_REASON_NOT_FOUND, M_REASON_NAME_TAKEN, M_REASON_INVALID, M_REASON_FETCH_FAILED,
} from './modelcmd'

// 真实命令走 8s：拉取模型是外网请求，2s 不够（projects 类命令默认也是 8s）。
const M_TIMEOUT_MS = 8000

// ---------- 入参折叠（camelCase → snake_case）----------
//
// 调用方（视图层）按 JS 习惯写 camelCase，命令入参一律 snake_case（与 memoc 既有的
// workspace_id / max_bytes 一致；字段名常量在 modelcmd.js）。
// 显式表优先（保证与 model_cmd.h 逐字对齐），未登记的走通用正则兜底。
const CAMEL_ALIASES = {
  providerId: M_F_PROVIDER_ID,
  apiKey: M_F_API_KEY,
  modelId: 'model_id',
  displayName: 'display_name',
  apiType: 'api_type',
  baseUrl: 'base_url',
  apiFormat: 'api_format',
  isDefault: 'is_default',
  modelType: 'model_type',
  contextWindow: 'context_window',
  maxOutput: 'max_output',
  sortOrder: 'sort_order',
}

/** 单个键的折叠：`providerId`→`provider_id`、`ids`→`ids`（已是 snake 的原样返回） */
export function foldKey(key) {
  if (Object.prototype.hasOwnProperty.call(CAMEL_ALIASES, key)) return CAMEL_ALIASES[key]
  return String(key).replace(/[A-Z]/g, (c) => '_' + c.toLowerCase())
}

/** 整包折叠：null/undefined 得 `{}`；值原样带过去（含嵌套的 `provider` / `model`） */
export function foldParams(params) {
  const out = {}
  const src = params || {}
  for (const k of Object.keys(src)) out[foldKey(k)] = src[k]
  return out
}

// ---------- 回包取值 ----------
// 列表类命令的回包形状有两种可能（后端在写）：`{ ok, providers }` 或直接 `[…]`。
// 两种都认 —— 但**不假设**其中一种，取不到就回空数组并在调用方按「读不到」处理。
function listOf(res, key) {
  if (Array.isArray(res)) return res
  if (res && Array.isArray(res[key])) return res[key]
  return []
}

export const providersOf = (res) => listOf(res, M_F_PROVIDERS)
export const endpointsOf = (res) => listOf(res, M_F_ENDPOINTS)
export const modelsOf = (res) => listOf(res, M_F_MODELS)

/** 拉取模型的回包：通常是 `{ ok, models:[id…] }` 或直接 `[id…]` */
export function fetchedIdsOf(res) {
  if (Array.isArray(res)) return res
  if (res && Array.isArray(res[M_F_MODELS])) return res[M_F_MODELS]
  return []
}

// ---------- 对话页（Z5）模型下拉的进项口径 ----------
//
// v4（用户拍板「模型全列表」）：不再按 category 过滤（category 已整体删除）——
//    所有在用模型（status !== 0）都进下拉；后端 resolveChatModel 同口径。

/** model_list_all 的回包 → 可直接进下拉的模型行 */
export function chatModelsOf(res) {
  return modelsOf(res).filter((m) => m && m.status !== 0)
}

/**
 * 下拉的默认值：`is_default === 1` 的第一条；没有 ⇒ 列表第一条；列表为空 ⇒ `null`
 * （调用方据此**不下发** model_id，让后端回落**模型库里的全局默认模型** =
 *   registry.db models 表中 is_default=1 的那一行；v1.14.0 起 settings.json 已删除）。
 */
export function defaultChatModel(list) {
  if (!Array.isArray(list) || list.length === 0) return null
  return list.find((m) => m.is_default === 1) || list[0]
}

/** 下拉选项形状：`{ id, label }`（id = 模型行主键 mid，整数） */
export function toModelOption(m) {
  return { id: m.mid, label: m.display_name || m.model_id }
}

/** 业务态 reason → 给用户看的一句话（🔴 拿不到 reason 也要有话可说，不许静默） */
export function reasonMessage(reason, cmd) {
  if (reason === M_REASON_NOT_FOUND) return '目标不存在（可能已被删除）'
  if (reason === M_REASON_NAME_TAKEN) return '该名称已被占用，请换一个'
  if (reason === M_REASON_INVALID) return '入参不合法（后端拒收）'
  if (reason === M_REASON_FETCH_FAILED) return '从供应商拉取模型失败（Base URL / API Key / 端点路径可能不对）'
  return `${cmd || '命令'} 失败${reason ? `（reason=${reason}）` : ''}`
}

/** 命令是否成功：无回包 / ok:false 都算失败（与 projects/commandsBase.js 的判据一致） */
export function isOk(res) {
  return !!(res && typeof res === 'object' && res.ok !== false)
}

// ---------- 模型库变更广播（跨组件统一通知机制）----------
//
// 🔴 为什么需要：`models.is_default` 是**全局唯一**（全库仅 1 行 =1，代表全局默认模型），
//    但设置页（ModelManagement）与对话页的模型下拉（App.jsx 的 chatModels）**各自持有独立 state**。
//    在设置页「设为全局默认」后，若不同步广播，对话页下拉的当前值会继续停在旧默认上 ——
//    用户看到的是「我设了默认，聊天却还用老的」，且零报错。
//    这里用 window 自定义事件做唯一通知口：写方 = modelActions 保存成功后；读方 = App.jsx 重拉列表。
//    事件名带前缀，避免与 bridge.js 的 C++ 事件通道（window.onCppEvent）混淆。
export const MODELS_CHANGED_EVENT = 'memoc:models-changed'

/** 广播「模型库已变更」（设置页任何写库成功后调用） */
export function notifyModelsChanged() {
  if (typeof window !== 'undefined' && typeof window.dispatchEvent === 'function') {
    window.dispatchEvent(new CustomEvent(MODELS_CHANGED_EVENT))
  }
}

// ---------- 真/假二选一 ----------
async function callOrMock(cmd, params, mock) {
  if (bridgeAvailable()) return callGlobalBridge(cmd, params, M_TIMEOUT_MS)
  return mock()
}

// ---------- 13 条命令 ----------

export const providerApi = {
  // 供应商
  /** provider_list → { ok, providers[] }（或直接数组） */
  async list() {
    return callOrMock(M_CMD_PROVIDER_LIST, {}, () => mockProviderBridge.provider_list())
  },
  /** provider_save { provider } → 新建供应商行 */
  async save(provider) {
    const p = { [M_F_PROVIDER]: foldParams(provider) }
    return callOrMock(M_CMD_PROVIDER_SAVE, p, () => mockProviderBridge.provider_save(provider))
  },
  /** provider_update { id, provider } → 原地更新（不换行主键） */
  async update(id, provider) {
    const p = { [M_F_ID]: id, [M_F_PROVIDER]: foldParams(provider) }
    return callOrMock(M_CMD_PROVIDER_UPDATE, p, () => mockProviderBridge.provider_update(id, provider))
  },
  /** provider_delete { id } —— 业务态（not_found）不 throw */
  async remove(id) {
    return callOrMock(M_CMD_PROVIDER_DELETE, { [M_F_ID]: id },
      () => mockProviderBridge.provider_delete(id))
  },

  // 端点
  /** endpoint_list { provider_id } → { ok, endpoints[] } */
  async listEndpoints(providerId) {
    const p = { [M_F_PROVIDER_ID]: providerId }
    return callOrMock(M_CMD_ENDPOINT_LIST, p, () => mockProviderBridge.endpoint_list(providerId))
  },
  /** endpoint_save { endpoint } */
  async saveEndpoint(endpoint) {
    const p = { [M_F_ENDPOINT]: foldParams(endpoint) }
    return callOrMock(M_CMD_ENDPOINT_SAVE, p, () => mockProviderBridge.endpoint_save(endpoint))
  },
  /** endpoint_delete { id } */
  async removeEndpoint(id) {
    return callOrMock(M_CMD_ENDPOINT_DELETE, { [M_F_ID]: id },
      () => mockProviderBridge.endpoint_delete(id))
  },

  // 模型
  /** model_list { provider_id } → { ok, models[] } */
  async listModels(providerId) {
    const p = { [M_F_PROVIDER_ID]: providerId }
    return callOrMock(M_CMD_MODEL_LIST, p, () => mockProviderBridge.model_list(providerId))
  },
  /** model_list_all → 全部供应商的模型 */
  async listAllModels() {
    return callOrMock(M_CMD_MODEL_LIST_ALL, {}, () => mockProviderBridge.model_list_all())
  },
  /** model_save { model } —— (provider_id, model_id) 唯一 ⇒ 真 UPSERT、不换 mid */
  async saveModel(model) {
    const p = { [M_F_MODEL]: foldParams(model) }
    return callOrMock(M_CMD_MODEL_SAVE, p, () => mockProviderBridge.model_save(model))
  },
  /** model_delete { mid } —— mid 是**模型行主键**（不是 model_id 字符串） */
  async removeModel(mid) {
    return callOrMock(M_CMD_MODEL_DELETE, { [M_F_MID]: mid },
      () => mockProviderBridge.model_delete(mid))
  },
  /** model_delete_by_ids { mids } —— 差集删除走这条，一次 IPC 只回一个包 */
  async removeModels(mids) {
    return callOrMock(M_CMD_MODEL_DELETE_BY_IDS, { [M_F_MIDS]: mids || [] },
      () => mockProviderBridge.model_delete_by_ids(mids))
  },

  /** llm_fetch_models { endpoint, api_key } —— 复用现有拉取能力 */
  async fetchModels(endpoint, apiKey) {
    const p = { [M_F_ENDPOINT]: endpoint, [M_F_API_KEY]: apiKey }
    return callOrMock(M_CMD_FETCH_MODELS, p, () => mockProviderBridge.llm_fetch_models(endpoint))
  },

  /**
   * 连接测试：**真发一条最小 chat 请求**（不是打 models 端点）。
   *
   * 🔴 不能用 models 做判据：很多供应商不开放 `/models`（火山方舟、MiMo 的 anthropic 端点……），
   *    那样「连接测试失败」会与「聊天不可用」混为一谈。这里 400 也算连通 —— 见后端 cmdTestChat。
   */
  async testChat(endpoint, apiKey, apiType, model) {
    const p = {
      [M_F_ENDPOINT]: endpoint,
      [M_F_API_KEY]: apiKey,
      api_type: apiType || 'openai',
      model: model || '',
    }
    return callOrMock(M_CMD_TEST_CHAT, p, () => ({ ok: true, http_status: 200, elapsed_ms: 0 }))
  },
}

// ============================================================
// dev mock（🔴 不写库，只供浏览器预览骨架；memoc.exe 内永远走真实 IPC）
// ============================================================
let mockSeq = 100
const nextId = () => ++mockSeq

function mockProvider(id, name, displayName, baseUrl) {
  return {
    id, name, display_name: displayName, icon: name.slice(0, 2).toUpperCase(),
    api_type: 'openai', base_url: baseUrl, api_key: '', api_format: 'chat_completions',
    status: 1, sort_order: id, extra: '', created_at: Date.now(), updated_at: Date.now(),
  }
}

function mockModel(mid, providerId, modelId, type = 'text') {
  return {
    mid, provider_id: providerId, model_id: modelId, display_name: modelId,
    model_type: type, is_default: 0, status: 1,
    context_window: 131072, max_output: 8192,
    pricing: '', extra: '', sort_order: mid, created_at: Date.now(), updated_at: Date.now(),
  }
}

const MOCK_PROVIDERS = [
  mockProvider(1, 'deepseek', '深度求索', 'https://api.deepseek.com'),
  mockProvider(2, 'openai', 'OpenAI', 'https://api.openai.com/v1'),
]
const MOCK_MODELS = [
  mockModel(11, 1, 'deepseek-chat'),
  mockModel(12, 1, 'deepseek-reasoner', 'reasoning'),
  mockModel(13, 2, 'gpt-4o', 'multimodal'),
]
const MOCK_ENDPOINTS = [
  { id: 21, provider_id: 1, path: '/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1, status: 1, sort_order: 1 },
  { id: 22, provider_id: 2, path: '/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1, status: 1, sort_order: 1 },
]

export const mockProviderBridge = {
  async provider_list() { return { ok: true, providers: MOCK_PROVIDERS.map((p) => ({ ...p })) } },
  async provider_save(provider) {
    const row = mockProvider(nextId(), (provider && provider.name) || 'custom',
      (provider && provider.display_name) || '自定义', (provider && provider.base_url) || '')
    MOCK_PROVIDERS.push(row)
    return { ok: true, provider: row }
  },
  async provider_update(id, provider) {
    const row = MOCK_PROVIDERS.find((p) => p.id === id) || mockProvider(id, 'custom', '自定义', '')
    return { ok: true, provider: { ...row, ...foldParams(provider) } }
  },
  async provider_delete(id) {
    const i = MOCK_PROVIDERS.findIndex((p) => p.id === id)
    if (i < 0) return { ok: false, reason: M_REASON_NOT_FOUND }
    MOCK_PROVIDERS.splice(i, 1)
    return { ok: true }
  },
  async endpoint_list(providerId) {
    return { ok: true, endpoints: MOCK_ENDPOINTS.filter((e) => e.provider_id === providerId) }
  },
  async endpoint_save(endpoint) {
    return { ok: true, endpoint: { id: nextId(), api_type: 'openai', is_default: 0, ...foldParams(endpoint) } }
  },
  async endpoint_delete() { return { ok: true } },
  async model_list(providerId) { return { ok: true, models: MOCK_MODELS.filter((m) => m.provider_id === providerId) } },
  async model_list_all() { return { ok: true, models: MOCK_MODELS.map((m) => ({ ...m })) } },
  async model_save(model) {
    const m = foldParams(model)
    return { ok: true, model: { mid: nextId(), is_default: 0, ...m } }
  },
  async model_delete() { return { ok: true } },
  async model_delete_by_ids() { return { ok: true } },
  // 🔴 预览里没有真实网络通道 ⇒ 如实回 ok:false（reason=fetch_failed），
  //    让调用方把「拉不到」显示出来 —— 不编一份假模型列表冒充供应商的返回。
  async llm_fetch_models() { return { ok: false, reason: M_REASON_FETCH_FAILED, models: [] } },
}
