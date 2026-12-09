// ConfirmModal.jsx — 删除确认弹层（Overlay）
// 数据：stats 占位参数（由 project_stats 后端命令提供，见 lib/projects.js）：{ sessions, messages, sizeMb, dbPath }。
// 设计稿 §3.3「删项目」：确认框必须写清 会话数 / 数据库文件路径 / 日志目录体积；§5.6 **默认焦点在「取消」**；颜色全部走 CSS 变量，无硬编码。
import { useRef } from 'react'
import Modal from './Modal'

// 统计清单（会话数 / 消息数 / 日志体积 / 数据库路径）。
function ConfirmStats({ stats }) {
  return (
    <ul className="z-confirm-stats">
      {stats.sessions != null && <li><b>{stats.sessions}</b> 个会话</li>}
      {stats.messages != null && <li><b>{stats.messages}</b> 条消息</li>}
      {stats.sizeMb != null && <li><b>{stats.sizeMb}</b> MB 日志</li>}
      {stats.dbPath && <li className="path">数据库：<code>{stats.dbPath}</code></li>}
    </ul>
  )
}

// 底部按钮行（取消 / 确认；**默认焦点在「取消」**）。
function ConfirmFooter({
  cancelText, confirmText, danger, busy, onConfirm, onClose, cancelRef,
}) {
  return (
    <>
      <button className="z-btn" ref={cancelRef} onClick={onClose} disabled={busy}>
        {cancelText}
      </button>
      <button
        className={`z-btn ${danger ? 'danger' : 'primary'}`}
        onClick={onConfirm}
        disabled={busy}
      >
        {busy ? '处理中…' : confirmText}
      </button>
    </>
  )
}

export default function ConfirmModal({
  open,
  title = '确认删除',
  message,
  stats,
  confirmText = '删除',
  cancelText = '取消',
  danger = true,
  busy = false,
  onConfirm,
  onClose,
}) {
  const cancelRef = useRef(null)

  const hasStats = stats && (stats.sessions != null || stats.messages != null || stats.sizeMb != null)

  return (
    <Modal
      open={open}
      title={title}
      onClose={busy ? undefined : onClose}
      width={420}
      initialFocusRef={cancelRef}
      footer={
        <ConfirmFooter
          cancelText={cancelText}
          confirmText={confirmText}
          danger={danger}
          busy={busy}
          onConfirm={onConfirm}
          onClose={onClose}
          cancelRef={cancelRef}
        />
      }
    >
      <p className="z-confirm-msg">{message}</p>

      {hasStats && <ConfirmStats stats={stats} />}

      <p className="z-confirm-warn">此操作不可恢复。</p>
    </Modal>
  )
}
