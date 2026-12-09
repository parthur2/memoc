// settings/useUiConfigForm.js —— 通用设置页的加载/保存/恢复默认逻辑
// 🔴 逻辑与文案**逐字搬自**原 components/zone/SettingsModal.jsx（2026-10-10 版）；单独成文件是因为那个组件的 load + save + 状态声明超 50 行上限。
// 而「内容与文案一个字都不许改」⇒ 只能把**逻辑**抽出来、字一个不动，不能靠删注释 / 合并行去凑行数。后端：config.ui.yaml + read_ui_config / write_ui_config。

import { useCallback, useEffect, useState } from 'react'
import { showToast } from '../../lib/toast'
import { readUiConfig, writeUiConfig, UI_CONFIG_DEFAULTS } from '../../lib/uiconfig'
import { setLang, t } from '../../lib/i18n'

// 界面语言键（与后端 base_config 的 ui.language 同名）。
const LANG_KEY = 'ui.language'

/** 读一次后端真值；失败 ⇒ cfg 置 null（控件随之置灰），错误文本交给横幅显示 */
async function loadConfig(s) {
  s.setLoading(true)
  s.setLoadErr('')
  s.setSaveErr('')
  s.setSaved(false)
  try {
    const res = await readUiConfig()
    const values = (res && typeof res === 'object' && res.values) || {}
    s.setCfg(values)
    s.setLocal({ ...UI_CONFIG_DEFAULTS, ...values })
    setLang(values[LANG_KEY])
  } catch (e) {
    // 后端未实现 ⇒ 明确显示缺口；控件置灰（不假装可编辑）。
    s.setCfg(null)
    s.setLoadErr(String((e && e.message) || e))
  } finally {
    s.setLoading(false)
  }
}

/** 只发改动项（后端做「读原文本 → 只替换值」以保留注释） */
function buildPatch(local, cfg) {
  const patch = {}
  for (const k of Object.keys(local)) {
    if (local[k] !== cfg[k]) patch[k] = local[k]
  }
  return patch
}

async function saveConfig(s) {
  if (s.cfg == null) return
  s.setSaving(true)
  s.setSaveErr('')
  const patch = buildPatch(s.local, s.cfg)
  try {
    const res = await writeUiConfig(patch)
    // 后端回全量生效值 —— 用它对齐表单（「保存后看到的」= 「下次启动读到的」）。
    if (res && res.values) {
      s.setCfg(res.values)
      s.setLocal({ ...UI_CONFIG_DEFAULTS, ...res.values })
      setLang(res.values[LANG_KEY])
    } else {
      s.setCfg((c) => ({ ...c, ...patch }))
      setLang(patch[LANG_KEY] || s.local[LANG_KEY])
    }
    // 后端只改「文件里已存在的键行」；未知键会进 not_found —— 如实提示，不假装都写进去了。
    const nf = (res && res.not_found) || []
    if (nf.length) {
      showToast(t('settings.general.toast_partial', { n: nf.length, keys: nf.join('、') }))
    } else {
      showToast(t('settings.general.toast_saved'))
    }
    s.setSaved(true)
  } catch (e) {
    // 🔴 失败必须可见 —— 绝不静默「没保存却像保存了」。
    s.setSaveErr(String((e && e.message) || e))
    showToast(t('settings.general.toast_failed', { err: (e && e.message) || e }))
  } finally {
    s.setSaving(false)
  }
}

export function useUiConfigForm() {
  // 已加载的真实配置（null = 未加载）
  const [cfg, setCfg] = useState(null)
  // 表单当前值（含未保存的改动）
  const [local, setLocal] = useState({})
  const [loadErr, setLoadErr] = useState('')
  const [loading, setLoading] = useState(false)
  const [saving, setSaving] = useState(false)
  const [saveErr, setSaveErr] = useState('')
  const [saved, setSaved] = useState(false)

  const load = useCallback(async () => {
    await loadConfig({ setCfg, setLocal, setLoadErr, setLoading, setSaveErr, setSaved })
  }, [])
  useEffect(() => { load() }, [load])

  const ready = cfg != null
  const setField = (k, v) => { setLocal((p) => ({ ...p, [k]: v })); setSaved(false); setSaveErr('') }
  const dirty = ready && JSON.stringify(local) !== JSON.stringify({ ...UI_CONFIG_DEFAULTS, ...cfg })

  const save = useCallback(async () => {
    await saveConfig({ cfg, local, setCfg, setLocal, setSaving, setSaveErr, setSaved })
  }, [cfg, local])

  function restoreDefaults() {
    // 设计稿 §5.5：恢复默认**只改表单不写盘**，直到用户点保存。
    setLocal({ ...UI_CONFIG_DEFAULTS })
    setSaved(false)
    setSaveErr('')
  }

  return {
    cfg, local, loadErr, loading, saving, saveErr, saved, ready, dirty,
    load, setField, save, restoreDefaults,
  }
}
