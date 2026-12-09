// settings/useCompressConfig.js —— 「上下文」页的 compress.yaml 加载 / 保存 / 恢复默认
// 后端：src/midware/config/compress_config.cpp + 桥命令 read_compress_config / write_compress_config / restore_compress_config（见 lib/compresslab.js）。
// 🔴 保存只改 system / prompt 两段（注释 / 其它参数 / 键序原样保留），保存后端重载注册表 ⇒ **立刻**生效；恢复默认 = 出厂快照(.bak)，没写过就没有。
import { useCallback, useEffect, useState } from 'react'
import { showToast } from '../../lib/toast'
import { readCompressConfig, writeCompressConfig, restoreCompressConfig } from '../../lib/compresslab'

async function loadConfig(s) {
  s.setLoading(true)
  s.setLoadErr('')
  s.setSaveErr('')
  s.setSaved(false)
  try {
    const res = await readCompressConfig()
    s.setCfg(res)
    s.setSystem(String(res.system || ''))
    s.setPrompt(String(res.prompt || ''))
  } catch (e) {
    s.setCfg(null)
    s.setLoadErr(String((e && e.message) || e))
  } finally {
    s.setLoading(false)
  }
}

async function saveConfig(s) {
  if (s.cfg == null) return
  s.setSaving(true)
  s.setSaveErr('')
  try {
    const res = await writeCompressConfig(s.system, s.prompt)
    s.setCfg((c) => ({ ...c, ...res }))
    s.setSystem(String((res && res.system) || s.system))
    s.setPrompt(String((res && res.prompt) || s.prompt))
    s.setSaved(true)
    showToast('已保存，压缩模板立即生效')
  } catch (e) {
    s.setSaveErr(String((e && e.message) || e))
    showToast(`保存失败：${(e && e.message) || e}`)
  } finally {
    s.setSaving(false)
  }
}

async function restoreConfig(s) {
  s.setSaving(true)
  s.setSaveErr('')
  try {
    const res = await restoreCompressConfig()
    s.setCfg((c) => ({ ...c, ...res }))
    s.setSystem(String((res && res.system) || ''))
    s.setPrompt(String((res && res.prompt) || ''))
    s.setSaved(true)
    showToast('已恢复出厂版本')
  } catch (e) {
    s.setSaveErr(String((e && e.message) || e))
    showToast(`恢复失败：${(e && e.message) || e}`)
  } finally {
    s.setSaving(false)
  }
}

export function useCompressConfig() {
  const [cfg, setCfg] = useState(null)
  const [system, setSystem] = useState('')
  const [prompt, setPrompt] = useState('')
  const [loadErr, setLoadErr] = useState('')
  const [loading, setLoading] = useState(false)
  const [saving, setSaving] = useState(false)
  const [saveErr, setSaveErr] = useState('')
  const [saved, setSaved] = useState(false)

  const load = useCallback(async () => {
    await loadConfig({ setCfg, setSystem, setPrompt, setLoadErr, setLoading, setSaveErr, setSaved })
  }, [])
  useEffect(() => { load() }, [load])

  const ready = cfg != null
  const dirty = ready && (system !== cfg.system || prompt !== cfg.prompt)

  const save = useCallback(async () => {
    await saveConfig({ cfg, system, prompt, setCfg, setSystem, setPrompt, setSaving, setSaveErr, setSaved })
  }, [cfg, system, prompt])

  const restore = useCallback(async () => {
    await restoreConfig({ setCfg, setSystem, setPrompt, setSaving, setSaveErr, setSaved })
  }, [])

  const edit = useCallback((which, value) => {
    if (which === 'system') setSystem(value)
    else setPrompt(value)
    setSaved(false)
    setSaveErr('')
  }, [])

  return {
    cfg, system, prompt, loadErr, loading, saving, saveErr, saved, ready, dirty,
    load, edit, save, restore,
  }
}
