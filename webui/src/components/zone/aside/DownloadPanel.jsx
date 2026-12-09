// DownloadPanel.jsx —— 辅助区 · 下载页：三个分类 tab + 行列表 + 新建下载对话框 + 清空垃圾箱。
// 数据源 = lib/download.js 的 download_list（页面打开时 1s 轮询，关闭即停）。
import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import { Icon } from '../shared/icons'
import { showToast } from '../../../lib/toast'
import DownloadRow from './DownloadRow'
import {
  DL_TABS,
  dlCategoryOf,
  dlClearTrash,
  dlDelete,
  dlEnqueue,
  dlList,
  dlOpen,
  dlPause,
  dlResume,
} from '../../../lib/download'

const EMPTY = []

// 页内头部：三个分类 tab（带数量）+「+ 新建」+「清空垃圾箱」（仅垃圾箱页签显示）。
function PanelHead({ tab, counts, onTab, onNew, onClear }) {
  return (
    <div className="dl-head">
      <div className="dl-tabs">
        {DL_TABS.map((t) => (
          <button
            key={t.key}
            type="button"
            className={`dl-tab${tab === t.key ? ' on' : ''}`}
            onClick={() => onTab(t.key)}
          >
            {t.label}<span className="n">{counts[t.key]}</span>
          </button>
        ))}
      </div>
      <span className="sp" />
      <button className="dl-btn" type="button" onClick={onNew}>+ 新建</button>
      {tab === 'trash' ? <button className="dl-btn" type="button" onClick={onClear}>清空垃圾箱</button> : null}
    </div>
  )
}

// 行列表（空态文案按分类取）。
function PanelRows({ rows, emptyText, onPause, onResume, onRetry, onOpen, onDelete }) {
  if (!rows.length) return <div className="dl-empty">{emptyText}</div>
  return (
    <div className="dl-list">
      {rows.map((it) => (
        <DownloadRow
          key={it.id}
          item={it}
          onPause={onPause}
          onResume={onResume}
          onRetry={onRetry}
          onOpen={onOpen}
          onDelete={onDelete}
        />
      ))}
    </div>
  )
}

// 新建下载对话框：标题 + URL 输入 + 「开始下载」。
function NewDialog({ url, onUrl, onSubmit, onClose }) {
  return (
    <div className="dl-dialog" role="dialog" aria-label="新建下载">
      <div className="dl-dialog-h">
        <span className="t">新建下载</span>
        <button className="dl-x" type="button" aria-label="关闭" onClick={onClose}>
          <Icon name="close" size={13} />
        </button>
      </div>
      <div className="dl-dialog-b">
        <input
          className="dl-input"
          autoFocus
          value={url}
          placeholder="https://…"
          onChange={(e) => onUrl(e.target.value)}
          onKeyDown={(e) => { if (e.key === 'Enter') onSubmit() }}
        />
        <button className="dl-btn pri" type="button" disabled={!url.trim()} onClick={onSubmit}>开始下载</button>
      </div>
    </div>
  )
}

// 轮询：页面打开时 1s 拉一次 download_list，页面关闭（卸载）即停。
function useDownloadLoader(onItems) {
  const [err, setErr] = useState('')
  const busyRef = useRef(false)

  const load = useCallback(async () => {
    if (busyRef.current) return
    busyRef.current = true
    try {
      const next = await dlList()
      setErr('')
      if (onItems) onItems(next)
    } catch (e) {
      setErr(`下载失败：${e?.message || e}`)
    } finally {
      busyRef.current = false
    }
  }, [onItems])

  useEffect(() => {
    load()
    const t = setInterval(load, 1000)
    return () => clearInterval(t)
  }, [load])

  return { err, load }
}

// 动作：暂停 / 继续 / 重试 / 打开 / 删除 / 清空垃圾箱 / 新建（结果一律走 toast）。
function useDownloadActions(load) {
  const run = useCallback(async (fn, okMsg) => {
    try {
      await fn()
      if (okMsg) showToast(okMsg)
    } catch (e) {
      showToast(`下载失败：${e?.message || e}`)
    }
    await load()
  }, [load])

  return {
    onPause: (id) => run(() => dlPause(id), '已暂停'),
    onResume: (id) => run(() => dlResume(id), '已继续'),
    onRetry: (id) => run(() => dlResume(id), '已继续'),
    onOpen: (id) => run(() => dlOpen(id), ''),
    onDelete: (id, del) => run(() => dlDelete(id, del), '已删除'),
    onClear: () => run(() => dlClearTrash(), '垃圾箱已清空'),
    enqueue: (url) => run(() => dlEnqueue({ url }), '下载已入队'),
  }
}

export default function DownloadPanel({ items, onItems }) {
  const [tab, setTab] = useState('active')
  const [dlg, setDlg] = useState(false)
  const [url, setUrl] = useState('')
  const list = items || EMPTY
  const { err, load } = useDownloadLoader(onItems)
  const acts = useDownloadActions(load)

  const counts = useMemo(() => {
    const c = { active: 0, done: 0, trash: 0 }
    for (const it of list) c[dlCategoryOf(it)] += 1
    return c
  }, [list])

  const rows = useMemo(() => list.filter((it) => dlCategoryOf(it) === tab), [list, tab])
  const emptyText = (DL_TABS.find((t) => t.key === tab) || DL_TABS[0]).empty

  const submit = () => {
    const u = url.trim()
    if (!u) return
    setDlg(false)
    setUrl('')
    acts.enqueue(u)
  }

  return (
    <div className="dl-pane">
      <PanelHead
        tab={tab}
        counts={counts}
        onTab={setTab}
        onNew={() => setDlg(true)}
        onClear={acts.onClear}
      />
      {err ? <div className="dl-errbar">{err}</div> : null}
      <PanelRows
        rows={rows}
        emptyText={emptyText}
        onPause={acts.onPause}
        onResume={acts.onResume}
        onRetry={acts.onRetry}
        onOpen={acts.onOpen}
        onDelete={acts.onDelete}
      />
      {dlg ? (
        <NewDialog url={url} onUrl={setUrl} onSubmit={submit} onClose={() => setDlg(false)} />
      ) : null}
    </div>
  )
}
