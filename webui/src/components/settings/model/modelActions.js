// settings/model/modelActions.js —— 模型管理的动作层（供应商 CRUD / 端点 / 模型 / 连接测试）
// 提示走 `showToast`（lib/toast.js）；确认走 `ctx.ui.requestConfirm`（ConfirmModal + Promise）；命令名与字段名一律在 lib/providerApi.js / lib/modelcmd.js 里。
// 🔴 providerApi **ok:false 不 throw** ⇒ 每一步都要自己判并把 reason 翻成用户能看懂的话；任一命令失败都必须**可见**，不许静默。

import { providerApi, reasonMessage, endpointsOf, fetchedIdsOf, notifyModelsChanged } from '../../../lib/providerApi'
import { showToast } from '../../../lib/toast'
import { loadModelsInto } from './useModelState'
import { baseUrlProblem, endpointProblem, endpointOf, pathOf, endpointRowsToSave } from './endpointPath'
import { findTemplatePlan } from './constants'
import { keyHostHint } from './keyHostHint'

const fail = (cmd, res) => showToast(`${cmd} 失败：${reasonMessage(res && res.reason, cmd)}`)

// ---------- 「拉取模型 / 连接测试」的页内提示（不弹 toast）----------
//
// 🔴 这两个动作的结果必须**留在设置页里**：用户要照着失败原因去改 Base URL / API Key /
//    换 key，toast 两秒就飘走了，等他要改的时候已经看不见了。
//    后端回包已带 msg（人话原因）/ url（真正请求到的地址）/ http_status（0 = 连不上），
//    这里负责把它翻成「该去改哪一格」——只回一句「可能不对」等于没说。
const HTTP_HINT = {
  401: 'API Key 被供应商拒绝。Token Plan 的 key 是 tp-/ttp- 开头，按量付费是 sk- 开头，两者不通用。',
  403: '供应商拒绝访问（403）：key 没有这个接口的权限，或账号没开通对应的套餐。',
  404: '端点不存在（404）：Base URL 少了 /v1 这类前缀，或端点路径拼错（也检查是不是 /v1/v1 重复了一段）。'
    + '若路径确认没写错，则是该供应商不开放模型列表接口（火山方舟等）—— 改用「+ 手动添加」填模型 ID。',
  429: '请求过于频繁 / 额度用尽（429），稍后再试。',
}

// key 前缀与域名的**配对检查**在 ./keyHostHint.js（纯函数，可单独单测）；
// 这里只负责把它的建议拼进页内提示条。

/** 失败回包 → 页内提示条内容（title = 后端原话，detail = 可执行的下一步） */
function fetchNotice(cmd, res, form) {
  const status = Number(res && res.http_status) || 0
  const url = (res && res.url) || ''
  const bits = []
  if (HTTP_HINT[status]) bits.push(HTTP_HINT[status])
  else if (status >= 500) bits.push('供应商服务端错误（5xx），不是本地配置问题，稍后重试。')
  else if (!status) bits.push('网络层没连上：确认这台机器能访问该域名（代理 / 防火墙 / 集群区域是否选错）。')
  const kh = keyHostHint(form && form.apiKey, url)
  if (kh) bits.push(kh)
  return {
    kind: 'err',
    title: `${cmd}失败：${(res && res.msg) || '后端未返回原因'}`,
    detail: bits.join(' '),
    url,
  }
}

export function resetForm(ctx) {
  const { form, models } = ctx
  form.setDisplayName('')
  form.setBaseUrl('')
  form.setApiKey('')
  form.setApiFormat('chat_completions')
  form.setSelectedEndpoint('/chat/completions')
  form.setCustomEndpoint('')
  form.setUseCustomEndpoint(false)
  form.setSelectedPlan(null)
  form.setEndpoints([])
  models.setModels([])
  models.setFetchedModelIds([])
  models.setSelectedModelIds(new Set())
  models.setPendingModelTypes({})
}

export function applyPlan(form, plan) {
  form.setSelectedPlan(plan)
  form.setBaseUrl(plan.base_url)
  const defaultEp = plan.endpoints.find((e) => e.is_default === 1) ?? plan.endpoints[0]
  if (defaultEp) {
    form.setSelectedEndpoint(defaultEp.path)
    form.setUseCustomEndpoint(false)
  }
}

/**
 * 读回该供应商**已落库**的端点行，并回填下拉框的选中项。
 *
 * 🔴 端点下拉里的「现有列表」就是这里读回来的行；选中项 = 库里的默认端点（is_default=1），
 *    没有默认就取第一条。读不到（ok:false）必须留痕 —— 否则「库里存着、界面上没有」无从排查。
 */
async function loadProviderEndpoints(ctx, providerId) {
  const res = await providerApi.listEndpoints(providerId)
  if (res && res.ok === false) {
    fail('读取端点列表', res)
    ctx.form.setEndpoints([])
    return
  }
  const rows = endpointsOf(res)
  ctx.form.setEndpoints(rows)
  const def = rows.find((e) => e.is_default === 1) || rows[0]
  if (!def) return
  ctx.form.setSelectedEndpoint(def.path)
  ctx.form.setCustomEndpoint('')
  ctx.form.setUseCustomEndpoint(false)
}

export async function selectProvider(ctx, provider) {
  // 换供应商 ⇒ 上一条提示（是另一个供应商的）必须消失
  ctx.ui.setNotice(null)
  ctx.list.setSelectedProviderId(provider.id)
  ctx.list.setEditingProvider(provider)
  // 🔴 模板/套餐按**这个供应商自己的 base_url** 反查回填，套餐下拉因此在编辑态也能用
  //    （百炼要在「按量计费 / Token Plan」之间切）。反查不到就置空 —— 留着上一条的 plan
  //    会把「别的供应商的端点」写进当前供应商。
  const known = findTemplatePlan(provider.base_url)
  ctx.form.setTemplate(known?.template ?? null)
  ctx.form.setSelectedPlan(known?.plan ?? null)
  ctx.form.setDisplayName(provider.display_name)
  ctx.form.setBaseUrl(provider.base_url ?? '')
  ctx.form.setApiKey(provider.api_key ?? '')
  ctx.form.setApiFormat(provider.api_format)
  await loadProviderEndpoints(ctx, provider.id)
  await loadModelsInto(ctx, provider.id)
}

export function addProvider(ctx) {
  ctx.ui.setNotice(null)
  ctx.list.setSelectedProviderId(null)
  ctx.list.setEditingProvider(null)
  resetForm(ctx)
  ctx.ui.setShowTemplateDialog(true)
}

export function selectTemplate(ctx, template) {
  ctx.form.setTemplate(template)
  ctx.form.setDisplayName(template.display_name)
  applyPlan(ctx.form, template.plans[0])
  ctx.form.setApiFormat(template.api_format)
  ctx.ui.setShowTemplateDialog(false)
}

export async function fetchModels(ctx) {
  const { form, models, ui } = ctx
  ui.setNotice(null)
  // 🔴 静默 return 是最贵的坏味道：三个前置条件分开报，用户才知道该去填哪一格。
  if (!form.baseUrl) { ui.setNotice({ kind: 'err', title: '请先填写 Base URL，再拉取模型' }); return }
  const badUrl = baseUrlProblem(form.baseUrl)
  if (badUrl) { ui.setNotice({ kind: 'err', title: badUrl }); return }
  const badEp = endpointProblem(form.baseUrl, pathOf(form))
  if (badEp) { ui.setNotice({ kind: 'err', title: badEp }); return }
  if (form.useCustomEndpoint && !form.customEndpoint) {
    ui.setNotice({ kind: 'err', title: '勾选了「自定义路径」，请先填写端点路径' })
    return
  }
  if (!form.apiKey) { ui.setNotice({ kind: 'err', title: '请先填写 API Key，再拉取模型' }); return }
  models.setFetching(true)
  const res = await providerApi.fetchModels(endpointOf(form), form.apiKey)
  models.setFetching(false)
  if (res && res.ok === false) {
    ui.setNotice(fetchNotice('拉取模型', res, form))
    return
  }
  const ids = fetchedIdsOf(res)
  models.setFetchedModelIds(ids)
  models.setSelectedModelIds(new Set(ids.filter((id) => models.selectedModelIds.has(id))))
  ui.setNotice(ids.length
    ? { kind: 'ok', title: `已从供应商拉取到 ${ids.length} 个模型`, detail: '勾选需要的模型后保存。' }
    : {
      kind: 'err',
      title: '连接成功，但供应商返回的模型列表为空',
      detail: '该 key 可能没有模型列表权限（很多订阅制端点只开放 chat 不开放 models）。'
        + '可以直接用右上角「+ 手动添加」填模型 ID。',
    })
}

/**
 * 生成不撞唯一约束的供应商 `name`（内部标识；UI 显示的是 display_name）
 *
 * 🔴 `providers.name` 是 UNIQUE，而「自定义」模板的 name 恒为 'custom'、内置模板恒为模板名
 * ⇒ 直接用模板名提交，第二个同模板供应商必然撞唯一约束。这里按「已有 + 自增后缀」去重。
 */
function uniqueProviderName(base, providers, selfId) {
  const taken = new Set(providers.filter((p) => p.id !== selfId).map((p) => p.name))
  if (!taken.has(base)) return base
  for (let i = 2; ; i++) {
    const candidate = `${base}-${i}`
    if (!taken.has(candidate)) return candidate
  }
}

function buildProviderPayload(ctx) {
  const { form, list } = ctx
  const editing = list.editingProvider
  const base = editing ? editing.name : (form.template?.name ?? 'custom')
  return {
    name: uniqueProviderName(base, list.providers, editing?.id),
    display_name: form.displayName,
    icon: form.template?.icon ?? editing?.icon ?? undefined,
    api_type: form.selectedPlan?.api_type ?? editing?.api_type ?? 'openai',
    // trim：从浏览器/文档里复制常带首尾空格，存进库后拼 URL 会带上它
    base_url: form.baseUrl.trim() || undefined,
    api_key: form.apiKey || undefined,
    api_format: form.apiFormat,
  }
}

async function persistProvider(ctx, payload) {
  const editing = ctx.list.editingProvider
  const res = editing
    ? await providerApi.update(editing.id, payload)
    : await providerApi.save(payload)
  if (res && res.ok === false) { fail('保存供应商', res); return null }
  return res && res.provider ? res.provider : res
}

/**
 * 落库端点：用户**实际选中的那条**（下拉 / 通用路径 / 自定义路径都算）= 默认端点。
 * 🔴 之前写的是「模板 plan 自带的端点清单」⇒ 用户选什么都不影响落库，自定义路径更是连行都没有。
 */
async function persistEndpoints(ctx, savedProvider) {
  const rows = endpointRowsToSave(ctx)
  if (rows.length === 0) return
  // 默认端点最后写：后端在 is_default=1 时会清掉同供应商其它行的默认标记。
  for (const row of [...rows].sort((a, b) => a.is_default - b.is_default)) {
    const res = await providerApi.saveEndpoint({
      provider_id: savedProvider.id,
      path: row.path, label: row.label, api_type: row.api_type, is_default: row.is_default,
    })
    // 单条失败不阻断主流程，但要留痕 —— 否则「端点没存上」会伪装成「功能不存在」。
    if (res && res.ok === false) fail('保存端点', res)
  }
}

/**
 * 把「勾选集」与「已存模型」的**差集**落库，返回失败清单
 *
 * 🔴 必须是差集、不能「全删重建」：models.mid 是会话上存着的流转值，全删重建会把
 * 历史会话里存的老 mid 全部换掉（memochat 现场报过「模型「53」不在模型库中」）。
 */
async function persistSelectedModels(ctx, savedProvider) {
  const existing = ctx.models.models.filter((m) => m.provider_id === savedProvider.id)
  const savedIds = new Set(existing.map((m) => m.model_id))
  const removed = existing.filter((m) => !ctx.models.selectedModelIds.has(m.model_id)).map((m) => m.mid)
  const added = [...ctx.models.selectedModelIds].filter((id) => !savedIds.has(id))

  const failures = []
  if (removed.length > 0) {
    const res = await providerApi.removeModels(removed)
    if (res && res.ok === false) failures.push(`取消勾选的 ${removed.length} 个模型：${reasonMessage(res.reason)}`)
  }
  for (const modelId of added) {
    const res = await providerApi.saveModel({
      provider_id: savedProvider.id,
      model_id: modelId,
      display_name: modelId,
      model_type: ctx.models.pendingModelTypes[modelId] ?? 'text',
    })
    if (res && res.ok === false) failures.push(`${modelId}：${reasonMessage(res.reason)}`)
  }
  return failures
}

function reportModelSaveFailures(failures) {
  const shown = failures.slice(0, 5).join('；')
  const rest = failures.length > 5 ? `；…另有 ${failures.length - 5} 个同样失败` : ''
  showToast(`${failures.length} 个模型没能保存：${shown}${rest}`)
}

export async function save(ctx) {
  // 🔴 坏地址不许入库：存进去之后每次拉取/聊天都失败，而报错只会说「可能不对」，
  //   用户根本猜不到是自己把两段地址粘在了一起。宁可在这里拦住并说清楚。
  const badUrl = baseUrlProblem(ctx.form.baseUrl)
  if (badUrl) { ctx.ui.setNotice({ kind: 'err', title: badUrl }); return }
  // 自定义路径没填内容 ⇒ 端点路径存不下去（存成空路径毫无意义），先说清楚再拦。
  if (ctx.form.useCustomEndpoint && !ctx.form.customEndpoint.trim()) {
    ctx.ui.setNotice({ kind: 'err', title: '勾选了「自定义路径」，请先填写端点路径' })
    return
  }
  const badEp = endpointProblem(ctx.form.baseUrl, pathOf(ctx.form))
  if (badEp) { ctx.ui.setNotice({ kind: 'err', title: badEp }); return }
  const saved = await persistProvider(ctx, buildProviderPayload(ctx))
  if (!saved) return
  await persistEndpoints(ctx, saved)
  const failures = await persistSelectedModels(ctx, saved)
  await ctx.list.loadProviders()
  ctx.list.setSelectedProviderId(saved.id)
  await selectProvider(ctx, saved)
  // 模型库变了（新增/删除模型）⇒ 广播给对话页下拉重拉（与 toggleDefault 同一通知口）
  notifyModelsChanged()
  if (failures.length > 0) reportModelSaveFailures(failures)
  else showToast('已保存供应商与模型')
}

export async function deleteProvider(ctx) {
  const editing = ctx.list.editingProvider
  if (!editing) return
  const ok = await ctx.ui.requestConfirm({
    title: '删除供应商',
    message: `确定要删除供应商「${editing.display_name}」吗？`,
    confirmText: '删除',
  })
  if (!ok) return
  const res = await providerApi.remove(editing.id)
  if (res && res.ok === false) { fail('删除供应商', res); return }
  await ctx.list.loadProviders()
  ctx.list.setSelectedProviderId(null)
  ctx.list.setEditingProvider(null)
  resetForm(ctx)
  // 该供应商的模型全被删 ⇒ 全局默认模型可能随之消失，广播让对话页下拉重拉
  notifyModelsChanged()
}

export async function testConnection(ctx) {
  const { form, models, ui, list } = ctx
  ui.setNotice(null)
  if (!form.baseUrl || !form.apiKey) {
    ui.setNotice({ kind: 'err', title: '请填写 Base URL 和 API Key' })
    return
  }
  const badUrl = baseUrlProblem(form.baseUrl)
  if (badUrl) { ui.setNotice({ kind: 'err', title: badUrl }); return }
  const badEp = endpointProblem(form.baseUrl, pathOf(form))
  if (badEp) { ui.setNotice({ kind: 'err', title: badEp }); return }

  // 🔴 真发一条最小 chat 请求，**不是**打 models 端点：
  //   很多供应商不开放 /models（火山方舟、MiMo 的 anthropic 端点），拿 models 判连通会把
  //   它们误报成失败。探测模型名取「已勾选的第一个 → 已存模型的第一个 → 空（后端用占位名）」，
  //   400「模型不存在」同样是连通的证据（鉴权与路由都过了），见下面的分档。
  const probeModel = [...models.selectedModelIds][0]
    || models.models[0]?.model_id
    || form.manualModelId?.trim()
    || ''
  const apiType = form.selectedPlan?.api_type ?? list.editingProvider?.api_type ?? 'openai'
  const fullUrl = endpointOf(form)
  const res = await providerApi.testChat(fullUrl, form.apiKey, apiType, probeModel)

  const status = Number(res && res.http_status) || 0
  const ms = Number(res && res.elapsed_ms) || 0
  // 400 / 422：请求到了业务层才被拒 ⇒ 端点、鉴权、协议全对，只是探测用的模型名不在套餐里。
  if (res && res.ok === false && (status === 400 || status === 422)) {
    ui.setNotice({
      kind: 'ok',
      title: `连接成功（端点与 API Key 都对，${ms} ms）`,
      detail: `探测请求被供应商按参数拒绝（HTTP ${status}）：多半是模型 ID「${probeModel || '占位名'}」`
        + '不在你的套餐/模型列表里。连通性没问题，保存后在模型列表里勾对的模型即可。',
      url: fullUrl,
    })
    return
  }
  if (res && res.ok === false) {
    ui.setNotice(fetchNotice('连接测试', res, form))
    return
  }
  ui.setNotice({
    kind: 'ok',
    title: `连接成功（HTTP ${status}，${ms} ms）`,
    detail: `已向该端点真实发送一条 1 token 的 chat 请求${probeModel ? `（模型 ${probeModel}）` : ''}。`,
    url: fullUrl,
  })
}

export function toggleModelSelection(ctx, modelId) {
  ctx.models.setSelectedModelIds((prev) => {
    const next = new Set(prev)
    if (next.has(modelId)) next.delete(modelId)
    else next.add(modelId)
    return next
  })
}

export function addManualModel(ctx) {
  const id = ctx.models.manualModelId.trim()
  if (!id) return
  ctx.models.setSelectedModelIds((prev) => new Set([...prev, id]))
  ctx.models.setFetchedModelIds((prev) => (prev.includes(id) ? prev : [...prev, id]))
  ctx.models.setPendingModelTypes((prev) => ({ ...prev, [id]: ctx.models.manualModelType }))
  ctx.models.setManualModelId('')
  ctx.models.setShowManualAdd(false)
}

function buildDefaultModelPayload(target) {
  return {
    provider_id: target.provider_id,
    model_id: target.model_id,
    display_name: target.display_name ?? undefined,
    model_type: target.model_type,
    is_default: 1,
    context_window: target.context_window ?? undefined,
    max_output: target.max_output ?? undefined,
    pricing: target.pricing,
    extra: target.extra,
  }
}

/**
 * 「设为全局默认模型」—— `models.is_default` 是**全局唯一**（后端 saveModel 置默认时清全库，另有唯一索引兜底）。
 * 🔴 保存后必须做两件事，缺一就会出现「设了默认，别处还显示旧的」：① 重拉**当前供应商**的模型列表；
 *   ② `notifyModelsChanged()` 跨组件广播（对话页下拉 App.jsx 的 chatModels 另持一份 state，不广播会停在旧默认上）。
 */
export async function toggleDefault(ctx, modelId) {
  const target = ctx.models.models.find((m) => m.model_id === modelId)
  if (!target || target.is_default === 1) return
  const res = await providerApi.saveModel(buildDefaultModelPayload(target))
  if (res && res.ok === false) { fail('设置默认模型', res); return }
  if (ctx.list.editingProvider) await loadModelsInto(ctx, ctx.list.editingProvider.id)
  notifyModelsChanged()
}

function selectEndpoint(ctx, value) {
  if (value === '__custom__') {
    ctx.form.setUseCustomEndpoint(true)
    ctx.form.setCustomEndpoint('')
  } else {
    ctx.form.setSelectedEndpoint(value)
    ctx.form.setUseCustomEndpoint(false)
  }
}

/** 从「勾选集 + 候选」里同时摘掉一个模型 ID */
function dropFromModelList(ctx, modelId) {
  ctx.models.setSelectedModelIds((prev) => {
    const next = new Set(prev)
    next.delete(modelId)
    return next
  })
  ctx.models.setFetchedModelIds((prev) => prev.filter((id) => id !== modelId))
}

export async function deleteSavedModel(ctx, model) {
  const ok = await ctx.ui.requestConfirm({
    title: '删除模型',
    message: `确定要删除模型「${model.model_id}」吗？删除会立即写入数据库，需要重新「拉取模型」才能找回。`,
    confirmText: '删除',
  })
  if (!ok) return
  const res = await providerApi.removeModel(model.mid)
  if (res && res.ok === false) { fail('删除模型', res); return }
  dropFromModelList(ctx, model.model_id)
  if (ctx.list.editingProvider) await loadModelsInto(ctx, ctx.list.editingProvider.id)
  // 删掉的可能正是全局默认模型 ⇒ 广播让对话页下拉重拉
  notifyModelsChanged()
}

/** 仅存在于候选里的模型：本地移除即可（尚未落库） */
export function removePendingModel(ctx, modelId) {
  dropFromModelList(ctx, modelId)
}

/** 空串 / 非法输入一律回落到默认值（与后端 model_save 的默认口径一致） */
function parsePositiveInt(raw, fallback) {
  const n = Number.parseInt(String(raw).trim(), 10)
  return Number.isFinite(n) && n > 0 ? n : fallback
}

/** 采样温度：空串 = 不配（后端用默认 0.7）；非数字 / 越界 ⇒ 不配。 */
function parseTemperature(raw) {
  const n = Number.parseFloat(String(raw).trim())
  return Number.isFinite(n) && n > 0 && n <= 2 ? n : null
}

/**
 * 组装 models.extra 的 JSON：只保留 temperature 一个键。
 * 🔴 extra 是**通用 JSON 列**（模型级参数都放这儿）⇒ 新增模型参数不新增 DB 列。
 * 其它键（历史遗留）原样保留，不丢。
 */
function buildExtraJson(target, temperature) {
  let base = {}
  const raw = target && target.extra
  if (raw) {
    try {
      const parsed = typeof raw === 'string' ? JSON.parse(raw) : raw
      if (parsed && typeof parsed === 'object' && !Array.isArray(parsed)) base = { ...parsed }
    } catch (e) {
      base = {}
    }
  }
  if (temperature == null) delete base.temperature
  else base.temperature = temperature
  return JSON.stringify(base)
}

function buildEditedModelPayload(target, draft, modelId) {
  // category / support_* 不编辑、不下发（后端协议里没有这些字段）。
  return {
    provider_id: target.provider_id,
    model_id: modelId,
    display_name: draft.displayName.trim() || modelId,
    model_type: draft.modelType,
    is_default: draft.isDefault ? 1 : 0,
    context_window: parsePositiveInt(draft.contextWindow, 131072),
    max_output: parsePositiveInt(draft.maxOutput, 8192),
    pricing: target.pricing,
    extra: buildExtraJson(target, parseTemperature(draft.temperature)),
    sort_order: target.sort_order,
  }
}

/** (provider_id, model_id) 是唯一键 ⇒ 改名必须先删旧行，否则会留下两条 */
async function persistModelEdit(ctx, target, draft, modelId) {
  if (modelId !== target.model_id) {
    const res = await providerApi.removeModel(target.mid)
    if (res && res.ok === false) { fail('删除旧模型行', res); return false }
    dropFromModelList(ctx, target.model_id)
  }
  const res = await providerApi.saveModel(buildEditedModelPayload(target, draft, modelId))
  if (res && res.ok === false) { fail('保存模型', res); return false }
  return true
}

export async function submitModelEdit(ctx) {
  const { target, draft } = ctx.edit
  if (!target || !draft) return
  const modelId = draft.modelId.trim()
  if (!modelId) { showToast('模型 ID 不能为空'); return }
  if (ctx.models.models.some((m) => m.mid !== target.mid && m.model_id === modelId)) {
    showToast(`该供应商下已存在模型「${modelId}」，请换一个模型 ID`)
    return
  }
  ctx.edit.setSaving(true)
  // 🔴 必须 try/finally：桥调用抛错（通道断 / 超时）时若不复位 saving，
  //    弹窗按钮会永远停在「保存中...」且 disabled ⇒ 用户看到的是「点保存没反应」。
  try {
    const done = await persistModelEdit(ctx, target, draft, modelId)
    if (done) {
      if (ctx.list.editingProvider) await loadModelsInto(ctx, ctx.list.editingProvider.id)
      // 编辑弹窗里的「设为全局默认模型」开关会改动全局默认 ⇒ 广播让对话页下拉重拉
      notifyModelsChanged()
      ctx.edit.closeEdit()
      showToast('已保存模型')
    }
  } catch (e) {
    showToast(`保存模型失败：${(e && e.message) || e || '未知错误'}`)
  } finally {
    ctx.edit.setSaving(false)
  }
}

export function createModelActions(ctx) {
  return {
    resetForm: () => resetForm(ctx),
    selectProvider: (provider) => selectProvider(ctx, provider),
    addProvider: () => addProvider(ctx),
    selectTemplate: (template) => selectTemplate(ctx, template),
    applyPlan: (plan) => applyPlan(ctx.form, plan),
    fetchModels: () => fetchModels(ctx),
    save: () => save(ctx),
    deleteProvider: () => deleteProvider(ctx),
    testConnection: () => testConnection(ctx),
    toggleModelSelection: (modelId) => toggleModelSelection(ctx, modelId),
    addManualModel: () => addManualModel(ctx),
    toggleDefault: (modelId) => toggleDefault(ctx, modelId),
    deleteSavedModel: (model) => deleteSavedModel(ctx, model),
    removePendingModel: (modelId) => removePendingModel(ctx, modelId),
    openModelEditor: (model) => ctx.edit.openEdit(model),
    submitModelEdit: () => submitModelEdit(ctx),
    reselectTemplate: () => {
      ctx.ui.setShowTemplateDialog(true)
      ctx.form.setTemplate(null)
      ctx.form.setSelectedPlan(null)
    },
    toggleManualAdd: () => ctx.models.setShowManualAdd(!ctx.models.showManualAdd),
    closeManualAdd: () => ctx.models.setShowManualAdd(false),
    selectAllModels: () => ctx.models.setSelectedModelIds(new Set(ctx.models.fetchedModelIds)),
    clearSelectedModels: () => ctx.models.setSelectedModelIds(new Set()),
    selectEndpoint: (value) => selectEndpoint(ctx, value),
  }
}
