// settings/model/useModelState.js —— 模型管理的状态 hooks
// 移植自 memochat 的 `settings/model/useModelState.ts`（4 个 hook + 编辑草稿）；命令名与字段名一律在 lib/providerApi.js / lib/modelcmd.js 里。
// 🔴 ① 加载失败**可见提示**（showToast），不是只 console.error；② `useModelUi` 用 zone/overlays/ConfirmModal + Promise 代替全局 `dialog.confirm`。

import { useCallback, useEffect, useState } from 'react'
import { providerApi, providersOf, modelsOf } from '../../../lib/providerApi'
import { showToast } from '../../../lib/toast'

export function useProviderList() {
  const [providers, setProviders] = useState([])
  const [selectedProviderId, setSelectedProviderId] = useState(null)
  const [editingProvider, setEditingProvider] = useState(null)

  const loadProviders = useCallback(async () => {
    const res = await providerApi.list()
    if (res && res.ok === false) {
      // 🔴 失败必须可见：不提示的话「后端命令没实现」与「一个供应商都没有」长得一样。
      setProviders([])
      showToast(`读取供应商列表失败：${res.reason ? `(${res.reason}) ` : ''}${res.msg || ''}`)
      return
    }
    setProviders(providersOf(res))
  }, [])

  useEffect(() => { loadProviders() }, [loadProviders])

  return {
    providers, selectedProviderId, editingProvider, loadProviders,
    setSelectedProviderId, setEditingProvider, setProviders,
  }
}

export function useProviderForm() {
  const [template, setTemplate] = useState(null)
  const [displayName, setDisplayName] = useState('')
  const [baseUrl, setBaseUrl] = useState('')
  const [apiKey, setApiKey] = useState('')
  const [apiFormat, setApiFormat] = useState('chat_completions')
  const [selectedEndpoint, setSelectedEndpoint] = useState('/chat/completions')
  const [customEndpoint, setCustomEndpoint] = useState('')
  const [useCustomEndpoint, setUseCustomEndpoint] = useState(false)
  const [selectedPlan, setSelectedPlan] = useState(null)
  // 该供应商**已落库**的端点行（= 端点下拉里的「现有列表」）：id/path/label/api_type/is_default
  const [endpoints, setEndpoints] = useState([])

  return {
    template, displayName, baseUrl, apiKey, apiFormat,
    selectedEndpoint, customEndpoint, useCustomEndpoint, selectedPlan, endpoints,
    setTemplate, setDisplayName, setBaseUrl, setApiKey, setApiFormat,
    setSelectedEndpoint, setCustomEndpoint, setUseCustomEndpoint, setSelectedPlan, setEndpoints,
  }
}

export function useModelSelection() {
  const [models, setModels] = useState([])
  const [fetchedModelIds, setFetchedModelIds] = useState([])
  const [selectedModelIds, setSelectedModelIds] = useState(() => new Set())
  const [pendingModelTypes, setPendingModelTypes] = useState({})
  const [fetching, setFetching] = useState(false)
  const [showManualAdd, setShowManualAdd] = useState(false)
  const [manualModelId, setManualModelId] = useState('')
  const [manualModelType, setManualModelType] = useState('text')

  return {
    models, fetchedModelIds, selectedModelIds, pendingModelTypes,
    fetching, showManualAdd, manualModelId, manualModelType,
    setModels, setFetchedModelIds, setSelectedModelIds, setPendingModelTypes,
    setFetching, setShowManualAdd, setManualModelId, setManualModelType,
  }
}

/**
 * UI 开关 + 确认框 + **页内提示条**；`requestConfirm` 返回 Promise<boolean>，由 ModelManagement 挂的 <ConfirmModal> 收口。
 * 这样 modelActions 里仍能写成 memochat 那样的 `await confirm(...)`。
 * 🔴 `notice` = 页内提示条（不弹 toast）：「拉取模型」「连接测试」的结果**必须留在页面上**（toast 会飘走，用户改 Base URL 时还要看见失败原因）。
 */
export function useModelUi() {
  const [showTemplateDialog, setShowTemplateDialog] = useState(false)
  const [confirm, setConfirm] = useState(null)
  const [notice, setNotice] = useState(null)

  const requestConfirm = useCallback((opts) => new Promise((resolve) => {
    setConfirm({ ...opts, resolve })
  }), [])

  const closeConfirm = useCallback((ok) => {
    setConfirm((prev) => { if (prev && prev.resolve) prev.resolve(!!ok); return null })
  }, [])

  return {
    showTemplateDialog, setShowTemplateDialog, confirm, requestConfirm, closeConfirm,
    notice, setNotice,
  }
}

/** 已保存模型 → 编辑草稿（数字列允许为空，空即表示「用默认值」） */
export function toEditDraft(model) {
  return {
    modelId: model.model_id,
    displayName: model.display_name ?? '',
    modelType: model.model_type ?? 'text',
    contextWindow: model.context_window == null ? '' : String(model.context_window),
    maxOutput: model.max_output == null ? '' : String(model.max_output),
    // 采样温度：存 models.extra 的 JSON（不新增列）⇒ 解析不出就是「没配」。
    temperature: readTemperature(model.extra),
    isDefault: model.is_default === 1,
  }
}

/** 从 models.extra 的 JSON 里读 temperature（解析失败 / 不是对象 / 不是数字 ⇒ 空串）。 */
export function readTemperature(extra) {
  if (!extra) return ''
  try {
    const obj = typeof extra === 'string' ? JSON.parse(extra) : extra
    const t = obj && typeof obj === 'object' ? obj.temperature : null
    return typeof t === 'number' && Number.isFinite(t) ? String(t) : ''
  } catch (e) {
    return ''
  }
}

export function useModelEdit() {
  const [target, setTarget] = useState(null)
  const [draft, setDraft] = useState(null)
  const [saving, setSaving] = useState(false)

  const openEdit = useCallback((model) => {
    setTarget(model)
    setDraft(toEditDraft(model))
    setSaving(false)
  }, [])

  const closeEdit = useCallback(() => {
    setTarget(null)
    setDraft(null)
    setSaving(false)
  }, [])

  const patchDraft = useCallback((patch) => {
    setDraft((prev) => (prev ? { ...prev, ...patch } : prev))
  }, [])

  return { target, draft, saving, setSaving, openEdit, closeEdit, patchDraft }
}

/** 读某个供应商的模型行；失败时提示（不静默），返回是否成功 */
export async function loadModelsInto(ctx, providerId) {
  const res = await providerApi.listModels(providerId)
  if (res && res.ok === false) {
    showToast(`读取模型列表失败：${res.reason ? `(${res.reason}) ` : ''}${res.msg || ''}`)
    return false
  }
  const list = modelsOf(res)
  const ids = list.map((m) => m.model_id)
  ctx.models.setModels(list)
  ctx.models.setSelectedModelIds(new Set(ids))
  ctx.models.setFetchedModelIds(ids)
  return true
}
