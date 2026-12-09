// PromptModal.jsx — 文本输入弹层（重命名工作区 / 项目 / 会话；新建工作区）
// 为什么不用 window.prompt：设计稿要求行内编辑或专用弹层；浏览器原生弹层在 CEF 里样式与主题完全脱节，且会阻塞渲染线程。
// 本仓统一用自绘弹层（不用 window.prompt / alert / confirm）；复用 Modal 基座（遮罩点击 / Esc / 焦点陷阱 / 焦点归还）与 .z-field 输入样式，与 ConfirmModal 同构。
import { useEffect, useRef, useState } from 'react'
import Modal from './Modal'

// 输入态：每次打开重置为传入的当前值 + 提交校验（空值或处理中不可提交）。
function usePromptValue({ initialValue, open, busy, onConfirm }) {
  const [value, setValue] = useState(initialValue)

  // 每次打开都重置为传入的当前值 —— 上一次编辑的残留不该带到下一次。
  useEffect(() => { if (open) setValue(initialValue) }, [open, initialValue])

  const trimmed = value.trim()
  const canSubmit = trimmed.length > 0 && !busy

  function submit() {
    if (!canSubmit) return
    onConfirm(trimmed)
  }

  return { value, onChange: (e) => setValue(e.target.value), canSubmit, submit }
}

// 输入区（label + 输入框；Enter 提交，Esc 由 Modal 基座统一处理）。
function PromptField({ label, value, placeholder, busy, inputRef, onChange, onSubmit }) {
  return (
    <div className="z-field">
      {label && <label htmlFor="z-prompt-input">{label}</label>}
      <input
        id="z-prompt-input"
        ref={inputRef}
        value={value}
        placeholder={placeholder}
        disabled={busy}
        onChange={onChange}
        onKeyDown={(e) => {
          // Enter 提交（Esc 由 Modal 基座统一处理）
          if (e.key === 'Enter') { e.preventDefault(); onSubmit() }
        }}
      />
    </div>
  )
}

// 底部按钮行（取消 / 确认）。
function PromptFooter({ busy, canSubmit, confirmText, onClose, onSubmit }) {
  return (
    <>
      <button className="z-btn" onClick={onClose} disabled={busy}>取消</button>
      <button className="z-btn primary" onClick={onSubmit} disabled={!canSubmit}>
        {busy ? '处理中…' : confirmText}
      </button>
    </>
  )
}

export default function PromptModal({
  open,
  title,
  label,
  initialValue = '',
  placeholder = '',
  confirmText = '保存',
  busy = false,
  onConfirm,
  onClose,
}) {
  const inputRef = useRef(null)
  const { value, onChange, canSubmit, submit } = usePromptValue({ initialValue, open, busy, onConfirm })

  return (
    <Modal
      open={open}
      title={title}
      onClose={busy ? undefined : onClose}
      width={420}
      initialFocusRef={inputRef}
      footer={
        <PromptFooter
          busy={busy}
          canSubmit={canSubmit}
          confirmText={confirmText}
          onClose={onClose}
          onSubmit={submit}
        />
      }
    >
      <PromptField
        label={label}
        value={value}
        placeholder={placeholder}
        busy={busy}
        inputRef={inputRef}
        onChange={onChange}
        onSubmit={submit}
      />
    </Modal>
  )
}
