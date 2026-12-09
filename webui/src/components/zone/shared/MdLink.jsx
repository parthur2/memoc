// MdLink.jsx —— markdown 里的一个链接：左键按种类默认打开，右键出菜单（内置浏览器 / 默认浏览器 / 文件查看 / 复制）。
// 种类判定与路径解析在 lib/mdLinks.js（纯函数）；打开动作由 MdLinkCtx 注入（壳体层）⇒ 渲染层不碰桥。
import { useCallback, useEffect, useMemo, useState } from 'react'
import { createPortal } from 'react-dom'
import {
  classifyMdLink, mdDirOf, mdFileUrl, mdLinkDefaultAction, mdLinkMenuItems, resolveMdFilePath,
} from '../../../lib/mdLinks'
import { copyText } from '../../../lib/clipboard'
import { useMdLinkCtx } from './MdLinkCtx'

// portal 的挂点：自建一个容器，**不直接挂 document.body**。
// 理由：body 是全局最容易被别的代码动的地方（导出日志、复制文本都往 body 里塞节点），
// 一旦 body 的子节点被换掉，React 卸载 portal 时就会 removeChild 失败（node is not a child）⇒ 整树崩。
function usePortalHost() {
  const [host] = useState(() => {
    if (typeof document === 'undefined') return null
    let el = document.getElementById('md-link-portal')
    if (!el) {
      el = document.createElement('div')
      el.id = 'md-link-portal'
      document.body.appendChild(el)
    }
    return el
  })
  return host
}

// 链接 → 实际目标：网址（url）或本地文件绝对路径（path）。
function resolveTarget(link, ctx) {
  if (link.kind === 'url' || link.kind === 'ext') return { url: link.url, path: '' }
  if (link.kind !== 'html' && link.kind !== 'file') return { url: '', path: '' }
  const dir = ctx.basePath ? mdDirOf(ctx.basePath) : (ctx.projectRoot || '')
  return { url: '', path: resolveMdFilePath(link.path, dir) }
}

// 打开动作的统一入口：builtin=内置浏览器 / external=系统默认浏览器 / fileview=文件查看 / copy=复制地址。
function runLinkAction(act, target, actions, href) {
  if (!actions) return
  // 🔴 本地文件走「外置」时要先拼成 file:// URL —— 后端只认 URL，不认裸路径。
  const u = act === 'external' && !target.url && target.path ? mdFileUrl(target.path)
    : (target.url || target.path)
  if (act === 'builtin' && u) actions.openBuiltin(u)
  else if (act === 'external' && u) actions.openExternal(u)
  else if (act === 'fileview' && target.path) actions.openFile(target.path)
  else if (act === 'copy') copyText(target.url || target.path || href)
}

// 右键菜单：按链接种类给动作；点外面 / Esc 关掉。
function MdLinkMenu({ at, items, onAction, onClose }) {
  const host = usePortalHost()
  useEffect(() => {
    const away = (e) => { if (!e.target.closest('.md-link-menu')) onClose() }
    const key = (e) => { if (e.key === 'Escape') onClose() }
    window.addEventListener('mousedown', away)
    window.addEventListener('keydown', key)
    return () => {
      window.removeEventListener('mousedown', away)
      window.removeEventListener('keydown', key)
    }
  }, [onClose])

  if (!items.length || !host) return null
  const w = 200
  const h = items.length * 26 + 8
  const left = Math.max(4, Math.min(at.x, (window.innerWidth || 1200) - w - 8))
  const top = Math.max(4, Math.min(at.y, (window.innerHeight || 800) - h - 8))
  // 菜单用 portal 挂到自建容器：markdown 的链接常在 <p> 里，<div> 落进 <p> 是非法 DOM 嵌套。
  return createPortal(
    <div className="md-link-menu" style={{ left, top }} role="menu">
      {items.map((it) => (
        <button
          key={it.key}
          className="md-link-menu-item"
          type="button"
          role="menuitem"
          data-md-menu={it.key}
          onClick={() => { onAction(it.key); onClose() }}
        >
          {it.label}
        </button>
      ))}
    </div>,
    host
  )
}

// 一个 markdown 链接：左键 = 按种类默认打开；中键 = 同样走内置浏览器；右键 = 菜单。
export default function MdLink({ href, children }) {
  const ctx = useMdLinkCtx()
  const [menu, setMenu] = useState(null)
  const link = useMemo(() => classifyMdLink(href), [href])
  const target = useMemo(() => resolveTarget(link, ctx), [link, ctx])
  const items = useMemo(() => mdLinkMenuItems(link.kind), [link.kind])

  const onClick = useCallback((e) => {
    const act = mdLinkDefaultAction(link.kind)
    if (act === 'none' || !ctx.actions) return
    e.preventDefault()
    runLinkAction(act, target, ctx.actions, href)
  }, [link.kind, target, ctx.actions, href])

  const onAuxClick = useCallback((e) => {
    if (e.button !== 1 || !ctx.actions) return
    e.preventDefault()
    runLinkAction('builtin', target, ctx.actions, href)
  }, [target, ctx.actions, href])

  const onContextMenu = useCallback((e) => {
    e.preventDefault()
    setMenu({ x: e.clientX, y: e.clientY })
  }, [])

  const onMenuAction = useCallback((act) => {
    runLinkAction(act, target, ctx.actions, href)
  }, [target, ctx.actions, href])

  return (
    <>
      <a
        className="md-link"
        href={href}
        onClick={onClick}
        onAuxClick={onAuxClick}
        onContextMenu={onContextMenu}
      >
        {children}
      </a>
      {menu ? (
        <MdLinkMenu at={menu} items={items} onAction={onMenuAction} onClose={() => setMenu(null)} />
      ) : null}
    </>
  )
}
