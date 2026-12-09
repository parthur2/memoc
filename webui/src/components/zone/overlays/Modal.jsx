// Modal.jsx — Overlay 基座（遮罩 + 居中卡片 + Esc 关闭 + 焦点陷阱骨架）
// 数据：无（纯容器）；title / subtitle / headerExtra 由 props 传入；设计稿 memoc_ui_design §2.2（Overlay 带）/ §5.6（弹层）。
// 焦点管理：打开时把焦点移入卡片（优先 initialFocusRef，否则第一个可聚焦元素，否则卡片本体）；Tab / Shift+Tab 在卡片内循环；Esc 关闭后把焦点还给打开前的元素。
import { useEffect, useRef } from 'react'
import { Icon } from '../shared/icons'

const FOCUSABLE =
  'a[href],button:not([disabled]),input:not([disabled]),textarea:not([disabled]),select:not([disabled]),[tabindex]:not([tabindex="-1"])'

// 焦点管理：打开时把焦点移入卡片、Tab 循环、Esc 关闭、关闭后把焦点还给原元素。
// 🔴 依赖只能是 open：onClose / initialFocusRef 身份每次渲染都变 ⇒ 依赖它们会让本 effect 每次重渲染都重跑，
// 而重跑 = 把焦点抢到「卡片里第一个可聚焦元素」⇒ 输入框里敲一个字焦点就被抢走。onClose 走 ref 持有。
function useModalFocus({ open, onClose, initialFocusRef, cardRef }) {
  const restoreRef = useRef(null)
  const closeRef = useRef(onClose)
  closeRef.current = onClose

  useEffect(() => {
    if (!open) return undefined
    restoreRef.current = document.activeElement
    const el = cardRef.current
    const initial = initialFocusRef && initialFocusRef.current
    const focusables = el ? el.querySelectorAll(FOCUSABLE) : []
    ;(initial || focusables[0] || el)?.focus?.()

    function onKey(e) {
      if (e.key === 'Escape') {
        e.stopPropagation()
        closeRef.current && closeRef.current()
        return
      }
      if (e.key !== 'Tab' || !el) return
      // 焦点陷阱：Tab 到头回到头
      const nodes = Array.from(el.querySelectorAll(FOCUSABLE)).filter((n) => n.offsetParent !== null || n === el)
      if (nodes.length === 0) { e.preventDefault(); el.focus(); return }
      const first = nodes[0]
      const last = nodes[nodes.length - 1]
      const active = document.activeElement
      if (e.shiftKey && active === first) { e.preventDefault(); last.focus() }
      else if (!e.shiftKey && active === last) { e.preventDefault(); first.focus() }
    }
    document.addEventListener('keydown', onKey, true)
    return () => {
      document.removeEventListener('keydown', onKey, true)
      const back = restoreRef.current
      if (back && typeof back.focus === 'function') back.focus()
    }
  }, [open])
}

// 弹层头部：标题 / 副标题 / 头部附加区 / 关闭按钮（没有标题也没有关闭按钮就不渲染）。
function ModalHeader({ title, subtitle, headerExtra, labelledBy, onClose }) {
  if (!title && !onClose) return null
  return (
    <div className="z-modal-h">
      <div className="z-modal-ht">
        {title && <h2 className="z-modal-title" id={labelledBy}>{title}</h2>}
        {subtitle && <p className="z-modal-sub">{subtitle}</p>}
        {headerExtra}
      </div>
      <button className="z-mini" title="关闭" aria-label="关闭" onClick={onClose}>
        <Icon name="close" size={14} />
      </button>
    </div>
  )
}

export default function Modal({
  open,
  title,
  subtitle,
  headerExtra,
  onClose,
  children,
  footer,
  width = 440,
  height,
  bodyClass,
  closeOnMask = true,
  initialFocusRef,
  labelledBy,
}) {
  const cardRef = useRef(null)
  useModalFocus({ open, onClose, initialFocusRef, cardRef })

  if (!open) return null

  return (
    <div className="z-overlay" onMouseDown={(e) => { if (closeOnMask && e.target === e.currentTarget) onClose && onClose() }}>
      <div
        className="z-modal"
        style={{ width, height }}
        role="dialog"
        aria-modal="true"
        aria-label={labelledBy ? undefined : title}
        aria-labelledby={labelledBy}
        ref={cardRef}
        tabIndex={-1}
      >
        <ModalHeader title={title} subtitle={subtitle} headerExtra={headerExtra} labelledBy={labelledBy} onClose={onClose} />
        <div className={`z-modal-body${bodyClass ? ` ${bodyClass}` : ''}`}>{children}</div>
        {footer && <div className="z-modal-f">{footer}</div>}
      </div>
    </div>
  )
}
