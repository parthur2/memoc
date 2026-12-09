// DownloadRow.jsx —— 下载页单行：文件名 + 进度条 + 尺寸/速度 + 动作区（暂停/继续/重试/打开 + 删除下拉）。
// 文案与状态映射见 lib/download.js（状态字）与 doc/product/official/app/download_engine.md。
import { useEffect, useState } from 'react'
import { dlFormatBytes, dlFormatSpeed, dlStateLabel } from '../../../lib/download'

// 每种状态对应的主按钮（文案表：暂停 / 继续 / 重试）。
const PRIMARY_ACT = {
  queued: { kind: 'pause', label: '暂停' },
  running: { kind: 'pause', label: '暂停' },
  paused: { kind: 'resume', label: '继续' },
  failed: { kind: 'retry', label: '重试' },
}

const MENU_W = 124
const MENU_H = 72

// 删除下拉（两项）：fixed 定位，避开 .aux-body 的滚动裁剪。
function DeleteMenu({ x, y, onPick }) {
  return (
    <div className="dl-menu" style={{ left: x, top: y }} role="menu" onMouseDown={(e) => e.stopPropagation()}>
      <button type="button" role="menuitem" onClick={() => onPick(true)}>删除本地文件</button>
      <button type="button" role="menuitem" onClick={() => onPick(false)}>只删除列表</button>
    </div>
  )
}

// 动作区：主按钮（暂停/继续/重试）+「打开」（已完成）+「删除 ▾」下拉。
function RowActions({ item, onPause, onResume, onRetry, onOpen, onDelete }) {
  const [menu, setMenu] = useState(null)

  useEffect(() => {
    if (!menu) return undefined
    const close = () => setMenu(null)
    document.addEventListener('mousedown', close)
    return () => document.removeEventListener('mousedown', close)
  }, [menu])

  const act = PRIMARY_ACT[item.state]
  const run = () => {
    if (!act) return
    if (act.kind === 'pause') onPause(item.id)
    else if (act.kind === 'resume') onResume(item.id)
    else onRetry(item.id)
  }
  const openDel = (e) => {
    const r = e.currentTarget.getBoundingClientRect()
    const x = Math.max(8, Math.min(r.right - MENU_W, window.innerWidth - MENU_W - 8))
    const below = r.bottom + 4
    const y = below + MENU_H > window.innerHeight ? Math.max(8, r.top - MENU_H - 4) : below
    setMenu({ x, y })
  }
  if (item.state === 'trashed') return null

  return (
    <div className="dl-acts">
      {act ? <button className="dl-btn" type="button" onClick={run}>{act.label}</button> : null}
      {item.state === 'completed' ? (
        <button className="dl-btn" type="button" onClick={() => onOpen(item.id)}>打开</button>
      ) : null}
      <button className="dl-btn" type="button" onClick={openDel}>删除 ▾</button>
      {menu ? (
        <DeleteMenu x={menu.x} y={menu.y} onPick={(del) => { setMenu(null); onDelete(item.id, del) }} />
      ) : null}
    </div>
  )
}

export default function DownloadRow({ item, onPause, onResume, onRetry, onOpen, onDelete }) {
  const total = Number(item.total_bytes) || 0
  const got = Number(item.downloaded_bytes) || 0
  const pct = total > 0 ? Math.min(100, Math.round((got / total) * 100)) : (item.state === 'completed' ? 100 : 0)
  const sizeText = total > 0 ? `${dlFormatBytes(got) || '0 B'} / ${dlFormatBytes(total)}` : dlFormatBytes(got)
  const speedText = dlFormatSpeed(item.speed)
  const label = dlStateLabel(item)
  const name = item.file_name || item.url || ''

  return (
    <div className="dl-row">
      <div className="dl-name" title={name}>{name}</div>
      <div className="dl-barline">
        <div className="dl-bar"><i style={{ width: pct + '%' }} /></div>
        <span className="dl-pct">{pct}%</span>
      </div>
      <div className="dl-meta">
        {label ? <span className={`dl-st ${item.state}`}>{label}</span> : null}
        {label && sizeText ? <span className="sep">·</span> : null}
        {sizeText ? <span className="dl-size">{sizeText}</span> : null}
        {speedText ? <span className="sep">·</span> : null}
        {speedText ? <span className="dl-speed">{speedText}</span> : null}
      </div>
      {item.error ? <div className="dl-reason">{item.error}</div> : null}
      <RowActions
        item={item}
        onPause={onPause}
        onResume={onResume}
        onRetry={onRetry}
        onOpen={onOpen}
        onDelete={onDelete}
      />
    </div>
  )
}
