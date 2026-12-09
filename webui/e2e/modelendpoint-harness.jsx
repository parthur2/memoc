// modelendpoint-harness.jsx —— 模型管理「端点路径」保存链路的 IPC 契约测试挂载页
// 回包由本页的假 bridge 回（内存 store），真实落库由 C++ 侧单测覆盖。
// 测的现象：选了「端点路径 / 自定义路径 / 现有列表」保存 ⇒ 端点必须真的写进库。
import React from 'react'
import { createRoot } from 'react-dom/client'
import ModelManagement from '../src/components/settings/ModelManagement'
import '../src/styles/settings.scss'

window.__ipcCalls = []

const store = {
  providers: [
    {
      id: 4, name: 'custom', display_name: 'workbuddy', icon: '+',
      api_type: 'openai', base_url: 'http://127.0.0.1:8787/v1', api_key: 'sk-fake',
      api_format: 'chat_completions', status: 1, sort_order: 4, extra: '{}',
    },
    {
      id: 5, name: 'bailian', display_name: '阿里云百炼', icon: '百',
      api_type: 'openai', base_url: 'https://dashscope.aliyuncs.com', api_key: 'sk-fake',
      api_format: 'chat_completions', status: 1, sort_order: 5, extra: '{}',
    },
  ],
  endpoints: [
    {
      id: 5, provider_id: 4, path: '/v1/chat/completions', label: 'Chat Completions',
      api_type: 'openai', is_default: 1, status: 1, sort_order: 0,
    },
    {
      id: 6, provider_id: 5, path: '/compatible-mode/v1/chat/completions', label: 'Chat Completions (OpenAI)',
      api_type: 'openai', is_default: 1, status: 1, sort_order: 0,
    },
  ],
  models: [{
    mid: 21, provider_id: 4, model_id: 'deepseek-v4-flash', display_name: 'deepseek-v4-flash',
    model_type: 'text', is_default: 1, status: 1, context_window: 131072, max_output: 8192,
  }],
}

// provider_save / provider_update 都按 id 落库：测试里有第二个供应商，合并进 providers[0] 会串供应商
function upsertProvider(p) {
  const nextId = store.providers.reduce((max, x) => Math.max(max, x.id), 0) + 1
  const id = p.id ?? nextId
  const row = { ...(store.providers.find((x) => x.id === id) || {}), ...p, id }
  const at = store.providers.findIndex((x) => x.id === id)
  if (at >= 0) store.providers[at] = row
  else store.providers.push(row)
  return row
}

function reply(cmd, p) {
  if (cmd === 'provider_list') return { ok: true, providers: store.providers }
  if (cmd === 'provider_save') return { ok: true, provider: upsertProvider(p.provider || {}) }
  if (cmd === 'provider_update') {
    return { ok: true, provider: upsertProvider({ ...(p.provider || {}), id: p.id }) }
  }
  if (cmd === 'endpoint_list') {
    return { ok: true, endpoints: store.endpoints.filter((e) => e.provider_id === p.provider_id) }
  }
  if (cmd === 'endpoint_save') {
    const e = p.endpoint || {}
    const hit = store.endpoints.find((x) => x.provider_id === e.provider_id && x.path === e.path)
    if (hit) {
      Object.assign(hit, e)
      if (e.is_default === 1) store.endpoints.forEach((x) => { if (x !== hit) x.is_default = 0 })
      return { ok: true, endpoint: hit }
    }
    const row = { id: 100 + store.endpoints.length, ...e }
    store.endpoints.push(row)
    if (row.is_default === 1) store.endpoints.forEach((x) => { if (x !== row) x.is_default = 0 })
    return { ok: true, endpoint: row }
  }
  if (cmd === 'model_list') {
    return { ok: true, models: store.models.filter((m) => m.provider_id === p.provider_id) }
  }
  if (cmd === 'model_list_all') return { ok: true, models: store.models }
  if (cmd === 'model_save') return { ok: true, model: p.model }
  return { ok: true }
}

window.cppBridge = function (cmd, a, b, c, sessionId) {
  const params = JSON.parse(a || '{}')
  window.__ipcCalls.push({ cmd, params })
  const res = reply(cmd, params)
  setTimeout(() => {
    try {
      if (window.onCppResult) window.onCppResult({ ...res, reqId: c, sessionId })
    } catch (_) { /* ignore */ }
  }, 0)
  return true
}

createRoot(document.getElementById('root')).render(<ModelManagement />)
