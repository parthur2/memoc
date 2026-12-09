// StepFeed.jsx — 辅助区 · 工具② · 任务步骤
// 唯一数据源 = messagelist.tasksteps（LLM 自报的 `<section tp=tasksteps>` 原文）：历史由 load_session_tasksteps 读库灌入，实时由后端同名事件推送（与落库原文逐字节相同）。
// 🔴 面板**只**显示这份步骤清单，不再回落到「工具调用 / plan 事件」（两个来源混在一张卡里含义不统一 ⇒ 那套回落代码全部删掉）；状态真源 = LLM 输出的 `status=`。

import { Icon } from '../shared/icons'
import { parseTaskSteps } from '../../../lib/sectionParse'

// 步骤 5 态 → 行 class + 图标 + 中文名（v1.15.0 需求 6）。
// class 沿用设计稿既有 .step-row.{done,run,todo,fail} 三态 + v1.15.0 补的 ignored。
const TASK_STATUS = {
  pending: { cls: 'todo',    icon: 'circle', label: '待执行' },
  running: { cls: 'run',     icon: 'spin',   label: '执行中' },
  ignored: { cls: 'ignored', icon: 'ignore', label: '已忽略' },
  done:    { cls: 'done',    icon: 'ok',     label: '完成' },
  failed:  { cls: 'fail',    icon: 'err',    label: '执行失败' },
}
const TASK_STATUS_FALLBACK = TASK_STATUS.pending

// 一行步骤：左图标 = 状态，右 = 标题（悬浮看描述），尾 = 步骤序号。
function TaskStepRow({ st }) {
  const meta = TASK_STATUS[st.status] || TASK_STATUS_FALLBACK
  return (
    <div className={`step-row ${meta.cls}`}>
      <span className="si"><Icon name={meta.icon} size={14} /></span>
      <span className="sx" title={st.description || meta.label}>
        {st.title || `步骤 ${st.index || '?'}`}
      </span>
      <span className="hd" title={meta.label}>{st.index || '—'}</span>
    </div>
  )
}

function StepCard({ agentName, tasksteps }) {
  // 解析 = lib/sectionParse.parseTaskSteps（与后端 section_parse 同一口径）。
  const ts = parseTaskSteps(tasksteps)
  const doneCount = ts.filter((s) => s.status === 'done').length
  return (
    <div className="tstep">
      <div className="tstep-h">
        <Icon name="list" size={13} />
        <b>任务步骤</b>
        <span className="pill" title="分母 = LLM 自报的步骤总数（messagelist.tasksteps）">
          已完成 {doneCount} / {ts.length} 步
        </span>
        <span className="sp" />
        <span style={{ fontFamily: 'var(--mono)', fontSize: 10.5 }}>{agentName || '—'}</span>
      </div>
      {ts.map((st, i) => <TaskStepRow key={`ts${st.index || i}`} st={st} />)}
    </div>
  )
}

// 空态：该会话还没有任何 tasksteps（从未产出过 / 读库失败）——
//   **不渲染空壳卡片**（与 v1.15.0 §5.3 第 17 条同口径），改出提示。
export default function StepFeed({ tasksteps, agentName }) {
  const hasAny = parseTaskSteps(tasksteps).length > 0
  return (
    <div className="steps-pane" aria-label="任务步骤">
      {hasAny ? (
        <StepCard tasksteps={tasksteps} agentName={agentName} />
      ) : (
        <div className="rempty">
          <div className="ic"><Icon name="steps" size={14} /></div>
          本会话还没有任务步骤。<br />
          LLM 输出 <b>&lt;section tp=tasksteps&gt;</b> 后在此显示。
        </div>
      )}
    </div>
  )
}
