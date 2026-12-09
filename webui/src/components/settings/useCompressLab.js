// settings/useCompressLab.js —— 「上下文」页的压缩测试台逻辑（模型选择 + 起任务 + 轮询结果）
// 后端：run_compress_test（起任务，立即回 job_id）+ run_compress_test_result（取结果）；桥命令跑在 CEF 的 UI 线程 ⇒ 后台跑 LLM、前端轮询。
// 🔴 选模型：下拉的 value 是**模型行主键 mid**（整数，不是模型名字符串 —— 名字可跨供应商重名）。
import { useCallback, useEffect, useState } from 'react'
import { runCompressTest } from '../../lib/compresslab'
import { chatModelsOf, defaultChatModel, MODELS_CHANGED_EVENT, providerApi } from '../../lib/providerApi'

/** 压缩测试台可选的模型列表（来自模型库 registry.db；口径与对话页的模型下拉同源）。
 *  拉不到 ⇒ 保持空列表（不编假数据）：下拉退化成「跟随全局默认模型」。 */
function useLabModels() {
  const [models, setModels] = useState([])
  const [modelId, setModelId] = useState(0)

  const reloadModels = useCallback(async () => {
    try {
      const res = await providerApi.listAllModels()
      if (res && res.ok === false) return
      const list = chatModelsOf(res)
      setModels(list)
      setModelId((cur) => {
        if (cur && list.some((m) => m.mid === cur)) return cur
        const def = defaultChatModel(list)
        return def ? def.mid : 0
      })
    } catch (_) { /* 桥不可用 / 超时：保持现状 */ }
  }, [])

  useEffect(() => { reloadModels() }, [reloadModels])
  // 模型库变了（设置页「模型」里增删改）⇒ 重拉下拉项（跨组件广播，见 providerApi 的注释）。
  useEffect(() => {
    if (typeof window === 'undefined' || typeof window.addEventListener !== 'function') return undefined
    const onChanged = () => { reloadModels() }
    window.addEventListener(MODELS_CHANGED_EVENT, onChanged)
    return () => window.removeEventListener(MODELS_CHANGED_EVENT, onChanged)
  }, [reloadModels])
  return { models, modelId, setModelId }
}

export function useCompressLab() {
  const [context, setContext] = useState('')
  const [demand, setDemand] = useState('')
  const [running, setRunning] = useState(false)
  const [result, setResult] = useState(null)
  const [err, setErr] = useState('')
  const { models, modelId, setModelId } = useLabModels()

  const run = useCallback(async () => {
    if (!context.trim()) {
      setErr('先粘一段要压缩的上下文内容')
      return
    }
    setRunning(true)
    setErr('')
    setResult(null)
    try {
      const res = await runCompressTest(context, demand, modelId)
      setResult(res)
      // 🔴 软诊断（调用成功但摘要不可用）：后端回 ok=true + err 有值 ⇒ 这里**不抛**，
      //    但要把原因显示出来（用户得知道到底是为什么），同时保留结果区供排查。
      if (res && res.err) setErr(String(res.err))
    } catch (e) {
      setErr(String((e && e.message) || e))
    } finally {
      setRunning(false)
    }
  }, [context, demand, modelId])

  const reset = useCallback(() => {
    setResult(null)
    setErr('')
  }, [])

  return {
    context, setContext, demand, setDemand, running, result, err, run, reset,
    models, modelId, setModelId,
  }
}
