// KeyHint.jsx — Z6 KeyHint（高 var(--status-h) = 24px，**底部全宽**）
// 带：Z6；类名取设计稿 .sbar / .vdiv / .sp / .ready / code 段；「底部全宽」的判据 = .sbar 是 .frame 的直系子元素且在 .body 之后（不在 .main 内）。
// 数据真源：会话行的 project_path + 会话标题、ui_event.h 的 r / tool 事件计数、paths 事件的 session_db；🔴 与设计稿有意差异（已上报）：设计稿是 TUI 键位，本组件只列**已真的接上**的键（Esc / ^N / ^B / ^1–2）。
export default function KeyHint({
  appName = 'memoc',
  projectPath,
  sessionLabel,
  round = 0,
  steps = 0,
  sessionDb,
  ready = true,
  version = 'v0.3.0',
  dbWritten,          // 未提供时不显示（真源里没有「已写行数」）
  proto = 0,          // schema 事件报的对端协议版本（0 = 尚未收到，则不显示）
}) {
  const dbName = sessionDb ? String(sessionDb).split(/[\\/]/).pop() : ''
  return (
    <div className="sbar" aria-label="Z6 KeyHint">
      <span title={projectPath || ''}>{appName}{projectPath ? ` · ${projectPath}` : ''}</span>
      <span className="vdiv" />
      <span>{sessionLabel || '未选择会话'}</span>
      <span className="vdiv" />
      <span style={{ fontFamily: 'var(--mono)' }}>r{round} · {steps} 步</span>
      <span className="vdiv" />
      <span>
        SQLite <code>{dbName || 'project.db'}</code>
        {typeof dbWritten === 'number' ? ` · 已写 ${dbWritten} 行` : ''}
      </span>
      <span className="sp" />
      <span><kbd>esc</kbd> 中断本轮</span>
      <span className="vdiv" />
      <span><kbd>^N</kbd> 新会话</span>
      <span className="vdiv" />
      <span><kbd>^B</kbd> 折叠项目栏</span>
      <span className="vdiv" />
      <span><kbd>^1</kbd>–<kbd>^2</kbd> 切页</span>
      <span className="sp" />
      <span className="ready"><i />{ready ? '待命' : '运行中'}</span>
      <span className="vdiv" />
      {proto > 0 ? <><code title="schema 事件报的对端协议版本">proto v{proto}</code><span className="vdiv" /></> : null}
      <code>{version}</code>
    </div>
  )
}
