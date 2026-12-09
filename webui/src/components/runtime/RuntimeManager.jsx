// RuntimeManager.jsx —— 语言与版本浮层：横向语言页签 + 已安装/可安装两张卡 + 本地环境搜索。
// 数据源 = lib/runtime.js 的桥命令（快照 / 进度 / 体积文案 / 安装事件全部由后端给，前端只渲染）。
// 作用域：全局 / 本项目（项目级需项目绝对路径，缺路径时该段禁用）。
import { useCallback, useEffect, useRef, useState } from 'react'
import Modal from '../zone/overlays/Modal'
import { Icon } from '../zone/shared/icons'
import { showToast } from '../../lib/toast'
import { t } from '../../lib/i18n'
import { useI18n } from '../../lib/useI18n'
import {
  RT_SCOPES,
  rtActivate,
  rtActivateLocal,
  rtAdd,
  rtCleanup,
  rtCleanupResult,
  rtInstall,
  rtList,
  rtRefresh,
  rtRefreshResult,
  rtRemove,
  rtRemoveResult,
  rtScanLocal,
  rtScanLocalResult,
  rtWaitJob,
} from '../../lib/runtime'

const EMPTY = []
const POLL_MS = 1000

// 忙碌槽位清单（任一非空 ⇒ 浮层锁定：会改状态的动作全部禁用）。
const LOCK_SLOTS = ['refresh', 'scan', 'install', 'activate', 'remove', 'cleanup', 'add']

// 版本行的稳定键（语言 + 版本）。
function vkey(langId, version) {
  return `${langId}|${version}`
}

// 浮层尺寸：宽 = 窗口 80%（窄窗 <800 取 90%，上限 760）；高 = 窗口 90%。
export function runtimeModalSize(winW, winH) {
  const narrow = winW < 800
  const w = Math.min(760, Math.max(520, Math.round(winW * (narrow ? 0.9 : 0.8))))
  return { width: w, height: Math.round(winH * 0.9) }
}

// 浮层数据源：打开时拉一次本地缓存，之后 1s 轮询（安装事件靠它；事件判定在后端）。
function useRuntimeFeed(open, scope, projectPath) {
  const [langs, setLangs] = useState(EMPTY)
  const [available, setAvailable] = useState(EMPTY)
  const [err, setErr] = useState('')
  const sinceRef = useRef(0)

  const reload = useCallback(async () => {
    const snap = await rtList({ scope, projectPath: scope === 'project' ? projectPath : '', sinceEventId: sinceRef.current })
    const rows = snap.languages || EMPTY
    for (const ev of snap.events || EMPTY) {
      showToast(ev.message || `${ev.lang} ${ev.version}`)
      if (Number(ev.id) > sinceRef.current) sinceRef.current = Number(ev.id)
    }
    setLangs(rows)
    setAvailable(snap.available || EMPTY)
  }, [scope, projectPath])

  useEffect(() => {
    if (!open) return undefined
    let alive = true
    const tick = async () => {
      try {
        await reload()
        if (!alive) return
        setErr('')
      } catch (e) {
        if (alive) setErr(e?.message || String(e))
      }
    }
    tick()
    const t = setInterval(tick, POLL_MS)
    return () => { alive = false; clearInterval(t) }
  }, [open, reload])

  return { langs, available, err, reload }
}

// 全部动作的忙碌槽位（值 = 谁在忙：语言 id / 版本键 / '' 表示空闲）。
function useRuntimeBusy() {
  const [busy, setBusy] = useState({
    refresh: '', scan: '', install: '', activate: '', remove: '', cleanup: '', add: '',
  })
  const mark = useCallback((slot, value) => {
    setBusy((b) => ({ ...b, [slot]: value }))
  }, [])
  return [busy, mark]
}

// 版本行动作（启用 / 删除 / 安装）：结果一律走 toast；删除走后台任务。
function useRuntimeActions(reload, scope, projectPath, mark) {
  const scopeArgs = scope === 'project' ? { scope, projectPath } : { scope }
  const run = useCallback(async (fn, okMsg) => {
    try {
      await fn()
      if (okMsg) showToast(okMsg)
    } catch (e) {
      showToast(e?.message || String(e))
    }
    await reload()
  }, [reload])

  const onActivate = async (lang, v) => {
    mark('activate', vkey(lang.id, v.version))
    await run(() => rtActivate({ lang: lang.id, version: v.version, ...scopeArgs }),
      t('runtime.toast.activated', { lang: lang.name, ver: v.version }))
    mark('activate', '')
  }

  const onRemove = async (lang, v) => {
    mark('remove', vkey(lang.id, v.version))
    try {
      const job = await rtRemove({ lang: lang.id, version: v.version })
      const res = await rtWaitJob(() => rtRemoveResult({ jobId: job.job_id }))
      if (res.success) showToast(t('runtime.toast.removed', { lang: lang.name, ver: v.version }))
      else showToast(res.err || t('runtime.toast.remove_failed'))
    } catch (e) {
      showToast(e?.message || String(e))
    }
    mark('remove', '')
    await reload()
  }

  const onInstall = async (lang, v) => {
    mark('install', vkey(lang.id, v.version))
    await run(() => rtInstall({ lang: lang.id, version: v.version }), '')
    mark('install', '')
  }

  const onUseLocal = async (lang, env) => {
    mark('activate', vkey(lang.id, env.version))
    await run(() => rtActivateLocal({ lang: lang.id, envId: env.id, ...scopeArgs }),
      t('runtime.toast.activated_local', { lang: lang.name, ver: env.version }))
    mark('activate', '')
  }

  return { onActivate, onRemove, onInstall, onUseLocal }
}

// 底部工具（添加语言 / 清理未使用）：结果一律走 toast；清理走后台任务。
function useRuntimeTools(reload, mark) {
  const onAdd = async (item) => {
    mark('add', item.id)
    try {
      await rtAdd({ lang: item.id })
      showToast(t('runtime.toast.added', { lang: item.name }))
    } catch (e) {
      showToast(e?.message || String(e))
    }
    mark('add', '')
    await reload()
  }

  const onCleanup = async () => {
    mark('cleanup', 'cleanup')
    try {
      const job = await rtCleanup()
      const res = await rtWaitJob(() => rtCleanupResult({ jobId: job.job_id }))
      const n = Number(res.removed) || 0
      showToast(n > 0 ? t('runtime.toast.cleaned', { n }) : t('runtime.toast.cleanup_none'))
    } catch (e) {
      showToast(e?.message || String(e))
    }
    mark('cleanup', '')
    await reload()
  }

  return { onAdd, onCleanup }
}

// 作用域分段控件（全局 / 本项目；无项目路径时「本项目」不可用）。
function ScopeSeg({ scope, onScope, projectReady }) {
  return (
    <div className="rt-seg" role="group" aria-label={t('runtime.scope.global')}>
      {RT_SCOPES.map((s) => (
        <button
          key={s.key}
          type="button"
          className={`rt-seg-btn${scope === s.key ? ' on' : ''}`}
          disabled={s.key === 'project' && !projectReady}
          onClick={() => onScope(s.key)}
        >
          {s.key === 'project' ? t('runtime.scope.project') : t('runtime.scope.global')}
        </button>
      ))}
    </div>
  )
}

// 语言页签条（横向）：一门语言一个页签；版本多时横向排比纵向列表好管。
function LangTabs({ langs, active, onTab }) {
  if (!langs.length) return null
  return (
    <div className="rt-tabs" role="tablist" aria-label="语言">
      {langs.map((l) => (
        <button
          key={l.id}
          type="button"
          role="tab"
          aria-selected={active === l.id}
          className={`rt-tab${active === l.id ? ' on' : ''}`}
          data-testid={`rt-tab-${l.id}`}
          onClick={() => onTab(l.id)}
        >
          {l.name}
        </button>
      ))}
    </div>
  )
}

// 家族标签（C++ 的编译器家族）+ 来源标签（本地 / memoc 内置）。
function TagCell({ flavor, source }) {
  return (
    <span className="rt-tagcell">
      {flavor ? <span className="rt-flav">{flavor}</span> : null}
      {source === 'local' ? <span className="rt-tag local">{t('runtime.local')}</span> : null}
      {source === 'builtin' ? <span className="rt-tag builtin">{t('runtime.builtin')}</span> : null}
    </span>
  )
}

// 一个版本行的动作区：当前 / 安装中 / 已装非当前 / 可安装（每个按钮各有自己的 loading 态）。
function RowActions({ lang, v, installing, busy, locked, onActivate, onRemove, onInstall }) {
  const key = vkey(lang.id, v.version)
  if (v.current) return <span className="rt-cur">{t('runtime.current')}</span>
  if (installing) {
    return (
      <button type="button" className="rt-btn" disabled>
        <Icon name="spin" size={11} className="rt-spin" />
        {t('runtime.installing', { pct: v.install_percent || 0 })}
      </button>
    )
  }
  if (v.installed) {
    return (
      <>
        <button type="button" className="rt-btn" disabled={locked} onClick={() => onActivate(lang, v)}>
          {busy.activate === key ? <Icon name="spin" size={11} className="rt-spin" /> : null}
          {t('runtime.enable')}
        </button>
        {v.builtin ? null : (
          <button type="button" className="rt-btn danger" disabled={locked} onClick={() => onRemove(lang, v)}>
            {busy.remove === key ? <Icon name="spin" size={11} className="rt-spin" /> : null}
            {t('runtime.remove')}
          </button>
        )}
      </>
    )
  }
  return (
    <button type="button" className="rt-btn pri" disabled={locked} onClick={() => onInstall(lang, v)}>
      {busy.install === key ? <Icon name="spin" size={11} className="rt-spin" /> : null}
      {t('runtime.install')}
    </button>
  )
}

// 一个 memoc 托管版本行：状态点 / 版本号 / 标签 / 体积 / 动作。
function VersionRow({ lang, v, busy, locked, onActivate, onRemove, onInstall }) {
  const installing = v.install_state === 'downloading' || v.install_state === 'installing'
  const size = v.installed ? (v.size_text || '') : ''
  return (
    <div className={`rt-row${v.current ? ' cur' : ''}`} data-testid="rt-row-memoc">
      <span className="rt-dot" />
      <span className="rt-ver">{v.version}</span>
      <TagCell source={v.builtin ? 'builtin' : ''} />
      <span className="rt-size">{size}</span>
      <span className="rt-acts">
        <RowActions
          lang={lang}
          v={v}
          installing={installing}
          busy={busy}
          locked={locked}
          onActivate={onActivate}
          onRemove={onRemove}
          onInstall={onInstall}
        />
      </span>
    </div>
  )
}

// 一行本地已装环境：数字 ID + 版本号 + 家族/来源标签 + 路径 + 切换。
function LocalEnvRow({ lang, env, busy, locked, onUseLocal }) {
  const key = vkey(lang.id, env.version)
  return (
    <div className={`rt-row${env.current ? ' cur' : ''}`} data-testid="rt-row-local">
      <span className="rt-dot" />
      <span className="rt-ver">{env.version}</span>
      <TagCell flavor={env.flavor} source="local" />
      <span className="rt-path" title={env.dir}>{env.dir}</span>
      <span className="rt-acts">
        <span className="rt-env-id" data-testid="rt-env-id">#{env.id}</span>
        {env.current ? (
          <span className="rt-cur">{t('runtime.current')}</span>
        ) : (
          <button type="button" className="rt-btn pri" data-testid="rt-switch-local" disabled={locked} onClick={() => onUseLocal(lang, env)}>
            {busy.activate === key ? <Icon name="spin" size={11} className="rt-spin" /> : null}
            {t('runtime.switch')}
          </button>
        )}
      </span>
    </div>
  )
}

// 一张卡（标题 + 计数 + 可滚动内容）。variant 决定布局口径：installed 滚动区固定 200px，avail 占满剩余。
function Card({ title, count, testid, variant, children }) {
  return (
    <div className={`rt-card ${variant}`} data-testid={testid}>
      <div className="rt-card-h">
        <span className="rt-card-t">{title}</span>
        <span className="rt-card-n">{t('runtime.count', { n: count })}</span>
      </div>
      <div className="rt-card-b">{children}</div>
    </div>
  )
}

// 语言组头：语言名 + 当前 + 搜索本地 + 刷新版本列表。
function LangHead({ lang, busy, locked, onRefresh, onScan }) {
  const refreshing = busy.refresh === lang.id
  const scanning = busy.scan === lang.id
  return (
    <div className="rt-lang-h">
      <span className="rt-lang-name">{lang.name}</span>
      <span className="rt-lang-cur">
        {lang.current ? <>{t('runtime.current')} <b>{lang.current}</b></> : t('runtime.not_installed')}
      </span>
      <button
        type="button"
        className="rt-btn ghost"
        data-testid="rt-scan-local"
        disabled={locked}
        onClick={onScan}
        title={t('runtime.scan_title')}
      >
        {scanning ? <Icon name="spin" size={12} className="rt-spin" /> : <Icon name="search" size={12} />}
        {t('runtime.scan_local')}
      </button>
      <button
        type="button"
        className="rt-btn ghost"
        data-testid="rt-refresh-lang"
        onClick={onRefresh}
        disabled={locked || !lang.version_source}
        title={lang.version_source ? '' : t('runtime.no_source')}
      >
        {refreshing ? <Icon name="spin" size={12} className="rt-spin" /> : null}
        {t('runtime.refresh')}
      </button>
    </div>
  )
}

// 已安装卡的内容：memoc 托管的已装版本 + 本地已装环境。
function InstalledRows({ lang, installed, locals, busy, locked, acts }) {
  if (installed.length === 0 && locals.length === 0) {
    return <div className="rt-empty">{t('runtime.empty_installed')}</div>
  }
  return (
    <>
      {installed.map((v) => (
        <VersionRow
          key={v.version}
          lang={lang}
          v={v}
          busy={busy}
          locked={locked}
          onActivate={acts.onActivate}
          onRemove={acts.onRemove}
          onInstall={acts.onInstall}
        />
      ))}
      {locals.map((env) => (
        <LocalEnvRow key={env.id} lang={lang} env={env} busy={busy} locked={locked} onUseLocal={acts.onUseLocal} />
      ))}
    </>
  )
}

// 一个语言页签的内容：组头 + 已安装卡 + 可安装卡。
function LangTab({ lang, busy, locked, onRefresh, onScan, acts }) {
  const installed = (lang.versions || []).filter((v) => v.installed)
  const avail = (lang.versions || []).filter((v) => !v.installed)
  const locals = lang.local_envs || []
  return (
    <div className="rt-lang">
      <LangHead
        lang={lang}
        busy={busy}
        locked={locked}
        onRefresh={onRefresh}
        onScan={onScan}
      />
      <Card title={t('runtime.installed')} count={installed.length + locals.length} testid="rt-card-installed" variant="installed">
        <InstalledRows
          lang={lang}
          installed={installed}
          locals={locals}
          busy={busy}
          locked={locked}
          acts={acts}
        />
      </Card>
      <Card title={t('runtime.available')} count={avail.length} testid="rt-card-avail" variant="avail">
        {avail.length === 0 ? (
          <div className="rt-empty">{t('runtime.empty_available')}</div>
        ) : (
          avail.map((v) => (
            <VersionRow
              key={v.version}
              lang={lang}
              v={v}
              busy={busy}
              locked={locked}
              onActivate={acts.onActivate}
              onRemove={acts.onRemove}
              onInstall={acts.onInstall}
            />
          ))
        )}
      </Card>
    </div>
  )
}

// 可添加语言列表（catalog 里尚未添加的语言）。
function AddLangPanel({ items, busy, locked, onPick }) {
  if (!items.length) return null
  return (
    <div className="rt-adds">
      {items.map((it) => (
        <button key={it.id} type="button" className="rt-add" disabled={locked} onClick={() => onPick(it)}>
          {busy.add === it.id ? <Icon name="spin" size={11} className="rt-spin" /> : null}
          {it.name}
        </button>
      ))}
    </div>
  )
}

// 底部动作条（+ 添加语言 / 清理未使用）—— 刷新版本列表挪到每个语言页签里了。
function FootBar({ busy, locked, onAdd, onCleanup }) {
  return (
    <div className="rt-foot">
      <button type="button" className="rt-btn ghost" disabled={locked} onClick={onAdd}>{t('runtime.add_lang')}</button>
      <span className="sp" />
      <button type="button" className="rt-btn ghost" disabled={locked} onClick={onCleanup}>
        {busy.cleanup ? <Icon name="spin" size={11} className="rt-spin" /> : null}
        {t('runtime.cleanup')}
      </button>
    </div>
  )
}

// 浮层主体：错误条 / 可添加语言 / 当前语言页签（空态文案逐字）。
function RuntimeBody({ feed, addOpen, active, onTab, acts, tools, busy, locked, onRefresh, onScan }) {
  const lang = feed.langs.find((l) => l.id === active) || feed.langs[0]
  return (
    <div className="rt-body">
      {feed.err ? <div className="rt-err">{feed.err}</div> : null}
      <LangTabs langs={feed.langs} active={lang ? lang.id : ''} onTab={onTab} />
      {addOpen ? <AddLangPanel items={feed.available} busy={busy} locked={locked} onPick={tools.onAdd} /> : null}
      {lang ? (
        <LangTab
          lang={lang}
          busy={busy}
          locked={locked}
          onRefresh={() => onRefresh(lang.id)}
          onScan={() => onScan(lang.id)}
          acts={acts}
        />
      ) : (
        <div className="rt-empty">{t('runtime.empty_none')}</div>
      )}
    </div>
  )
}

// 当前页签：语言列表变化后仍指向同一门；没了就落到第一门。
function useActiveLang(langs) {
  const [active, setActive] = useState('')
  useEffect(() => {
    if (!langs.length) { setActive(''); return }
    if (!langs.some((l) => l.id === active)) setActive(langs[0].id)
  }, [langs, active])
  return [active, setActive]
}

// 刷新结果的原因文案：后端给机器可读的原因码 ⇒ 按码本地化；没有码就用后端给的中文原因。
function refreshReason(item) {
  const key = item.code ? `runtime.fail.${item.code}` : ''
  const localized = key ? t(key) : ''
  if (localized && localized !== key) return localized
  return item.message || item.code || ''
}

// 单语言的两个动作：刷新官方版本列表 / 搜索本地环境（各带一个 busy 标记，按语言 id 记）。
// 后端起后台任务立即回 job_id ⇒ 这里只轮询结果，界面全程可交互（不再同步等 120s）。
function useLangTools(reload, mark) {
  const aliveRef = useRef(true)
  useEffect(() => () => { aliveRef.current = false }, [])

  const onRefresh = useCallback(async (langId) => {
    mark('refresh', langId)
    try {
      const job = await rtRefresh({ lang: langId })
      const res = await rtWaitJob(() => rtRefreshResult({ jobId: job.job_id }))
      // 🔴 成功与失败**分开报**：不再出现「已更新」与「失败」混在一句的旧文案。
      const failed = res.failed || []
      if (failed.length) {
        for (const f of failed) {
          const item = typeof f === 'string' ? { lang: f, code: '', message: f } : (f || {})
          showToast(t('runtime.toast.refresh_failed', {
            lang: item.lang || '',
            reason: refreshReason(item),
          }))
        }
      } else {
        showToast(t('runtime.toast.refreshed'))
      }
    } catch (e) {
      showToast(e?.message || String(e))
    }
    if (!aliveRef.current) return
    mark('refresh', '')
    await reload()
  }, [reload, mark])

  const onScan = useCallback(async (langId) => {
    mark('scan', langId)
    try {
      const job = await rtScanLocal({ lang: langId })
      const res = await rtWaitJob(() => rtScanLocalResult({ jobId: job.job_id }))
      const list = (res.langs || {})[langId] || []
      showToast(list.length ? t('runtime.toast.local_found', { n: list.length }) : t('runtime.toast.local_none'))
    } catch (e) {
      showToast(e?.message || String(e))
    }
    if (!aliveRef.current) return
    mark('scan', '')
    await reload()
  }, [reload, mark])

  return { onRefresh, onScan }
}

// 浮层尺寸随窗口自适应（打开时量一次 + 窗口变化时重算）。
function useModalSize(open) {
  const [size, setSize] = useState({ width: 760, height: 520 })
  useEffect(() => {
    if (!open) return undefined
    const fit = () => setSize(runtimeModalSize(window.innerWidth, window.innerHeight))
    fit()
    window.addEventListener('resize', fit)
    return () => window.removeEventListener('resize', fit)
  }, [open])
  return size
}

// 浮层打开时重置作用域与「添加语言」面板。
function useResetOnOpen(open) {
  const [scope, setScope] = useState('global')
  const [addOpen, setAddOpen] = useState(false)
  useEffect(() => {
    if (!open) return
    setScope('global')
    setAddOpen(false)
  }, [open])
  return [scope, setScope, addOpen, setAddOpen]
}

export default function RuntimeManager({ open, onClose, projectPath }) {
  useI18n()
  const [scope, setScope, addOpen, setAddOpen] = useResetOnOpen(open)
  const size = useModalSize(open)
  const feed = useRuntimeFeed(open, scope, projectPath)
  const [busy, mark] = useRuntimeBusy()
  const acts = useRuntimeActions(feed.reload, scope, projectPath, mark)
  const tools = useRuntimeTools(feed.reload, mark)
  const [active, setActive] = useActiveLang(feed.langs)
  const langTools = useLangTools(feed.reload, mark)
  const locked = LOCK_SLOTS.some((slot) => !!busy[slot])

  const onAddClick = () => {
    if (!feed.available.length) {
      showToast(t('runtime.no_addable'))
      return
    }
    setAddOpen((v) => !v)
  }

  return (
    <Modal
      open={open}
      title={t('runtime.title')}
      onClose={onClose}
      width={size.width}
      height={size.height}
      bodyClass="z-modal-body-flex"
      headerExtra={<ScopeSeg scope={scope} onScope={setScope} projectReady={!!projectPath} />}
      footer={(
        <FootBar busy={busy} onAdd={onAddClick} onCleanup={tools.onCleanup} locked={locked} />
      )}
    >
      <RuntimeBody
        feed={feed}
        addOpen={addOpen}
        active={active}
        onTab={setActive}
        acts={acts}
        tools={tools}
        busy={busy}
        locked={locked}
        onRefresh={langTools.onRefresh}
        onScan={langTools.onScan}
      />
    </Modal>
  )
}
