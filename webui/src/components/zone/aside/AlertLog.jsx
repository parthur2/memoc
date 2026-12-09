// AlertLog.jsx — Z3R2 AlertLog
// 🔴 v1.34.2：数据源 = 数据库（oplogs 的 error / warn 行 + toolcalls 里 status='error' 的失败工具行），打开会话时由 load_session_logs 一次取回；每行有标题 + 点击展开/收缩；按 ts_ms 升序。
// 级别判定的唯一实现 = logclassify.js::alertLevel（error → err 红；warn / aborted / truncated / loop → warn 黄）。
import { useState } from 'react'
import { Icon } from '../shared/icons'

function AlertRow({ row }) {
  const [open, setOpen] = useState(false)
  const title = row.title || (row.text || '').split('\n')[0] || '日志'
  const body = row.text || ''
  return (
    <div className={`al-row ${row.level}`}>
      <button
        type="button"
        className="al-head"
        onClick={() => setOpen((v) => !v)}
        aria-expanded={open}
        title={row.heuristic ? '级别由日志文本推断（wire 上没有 level 字段）' : '点击查看内容'}
      >
        <span className="ai"><Icon name={row.level === 'err' ? 'err' : 'warn'} size={13} /></span>
        <span className="at">{row.at}</span>
        <span className="am">{title}{row.heuristic ? ' ⁽ᵗᵉˣᵗ⁾' : ''}</span>
        <span className="al-toggle"><Icon name="chev" size={12} /></span>
      </button>
      {open ? (
        <pre className="al-body">{body}</pre>
      ) : null}
    </div>
  )
}

export default function AlertLog({ alerts, count, logDir }) {
  const list = Array.isArray(alerts) ? alerts : []
  return (
    <div className="rpart" aria-label="Z3R2 AlertLog">
      <div className="rpart-h">
        警告 / 错误 <span className="b">{count}</span>
        <span className="sp" />
        <span style={{ fontWeight: 400, fontFamily: 'var(--mono)', fontSize: 10.5 }}>数据库 · 点击展开</span>
      </div>
      <div className="rpart-b">
        {list.length === 0 ? (
          <div className="rempty">
            <div className="ic"><Icon name="ok" size={14} /></div>
            无警告
          </div>
        ) : (
          <>
            {list.map((a) => <AlertRow key={a.key} row={a} />)}
            <div className="al-row src">
              <span className="am">
                source → oplogs(error/warn) + toolcalls(status=error){logDir ? ' · ' + logDir : ''}
              </span>
            </div>
          </>
        )}
      </div>
    </div>
  )
}
