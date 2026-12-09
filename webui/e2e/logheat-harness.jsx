// logheat-harness.jsx —— Z2「日志」页**方框区**（热力图）的真 DOM 挂载页。
// 挂**真组件** LogMsgBoxes + LogRoundDetail + 真归一函数（buildBoxes），
// 数据是后端 load_session_msgdetail 回包的形状 ⇒ 渲染链路与线上一致。
import React from 'react'
import { createRoot } from 'react-dom/client'
import LogMsgBoxes from '../src/components/zone/pages/LogMsgBoxes'
import LogRoundDetail from '../src/components/zone/pages/LogRoundDetail'
import { buildBoxes } from '../src/lib/logBoxes'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// load_session_msgdetail 的回包（message + rounds[] + agents[]）。
const DETAIL = {
  message: {
    msg_id: 77, title: '帮我写一份 XX 方案，并派两个子 Agent 分头调研',
    summary: '', runstatus: 2, usage_tokens: 7000, createtime: 1000,
    alert: true, alert_count: 1,
  },
  rounds: [
    { round_no: 1, subid: 0, owner: 'main', rtype: 0, usage_tokens: 2400, alert: false, alert_count: 0,
      error: '', systemmsg: '你是调度 Agent', usermsg: '帮我写一份 XX 方案',
      think: '先派两个子 Agent', content: '已派出 2 个子 Agent', usage: '{"actual":{"context":2400}}',
      compressed_ctx: '',
      tools: [
        { toolcall_id: 1801, tool_name: 'agent_spawn', round_no: 1, target: '调研竞品',
          input: '{"title":"调研竞品"}', output: '{"ok":true}', status: 'done', errormsg: '', durations_ms: 120 },
        { toolcall_id: 1802, tool_name: 'shell', round_no: 1, target: 'ls',
          input: '{"cmd":"ls -la"}', output: '', status: 'error',
          errormsg: '命令超时(60000ms)，已终止该进程及其子进程(pid=4321)', durations_ms: 60000 },
      ] },
    // 🔴 压缩标签行（rtype=1）：与第 2 轮**同轮号**（同一次压缩事件）⇒ 方框区画**灰色方框**。
    { round_no: 2, subid: 0, owner: 'main', rtype: 1, usage_tokens: 0, alert: false, alert_count: 0,
      error: '', systemmsg: '', usermsg: '', think: '', content: '',
      compressed_ctx: '<history>…压缩后的上下文…</history>',
      usage: '{"compress":{"ctx_bytes":120000,"material_bytes":110000,"summary_bytes":4000,"material_pct":91.6,"summary_pct":3.3}}',
      tools: [] },
    { round_no: 2, subid: 0, owner: 'main', rtype: 0, usage_tokens: 3100, alert: true, alert_count: 1,
      error: '上游 502', systemmsg: '', usermsg: '', think: '', content: '汇总调研结果',
      compressed_ctx: '<history>…本轮压缩后送模型的上下文…</history>',
      usage: '{"actual":{"context":3100}}', tools: [] },
  ],
  agents: [
    { subid: 10, seq: 1, msg_id: 77, title: '调研竞品', runstatus: 2, status_text: 'done',
      alert: false, alert_count: 0, usage_tokens: 4200,
      rounds: [{ round_no: 1, subid: 10, owner: 'agent', usage_tokens: 4200, alert: false,
        alert_count: 0, error: '', systemmsg: '', usermsg: '调研竞品任务书',
        think: '先看竞品官网', content: '检索到 3 个竞品', usage: '', tools: [] }] },
    { subid: 11, seq: 2, msg_id: 77, title: '写方案', runstatus: 3, status_text: 'failed',
      alert: true, alert_count: 2, usage_tokens: 2100,
      rounds: [{ round_no: 1, subid: 11, owner: 'agent', usage_tokens: 2100, alert: true,
        alert_count: 2, error: 'LLM 调用失败', systemmsg: '', usermsg: '写方案任务书',
        think: '', content: '', usage: '', tools: [] }] },
  ],
}

const boxes = buildBoxes(DETAIL)

function Harness() {
  const [sel, setSel] = React.useState('')
  const [active, setActive] = React.useState('main')
  const all = [...boxes.rounds]
  for (const a of boxes.agents) all.push(...a.rounds)
  const cur = all.find((b) => b.key === sel) || null
  // 点方块 ⇒ 选中（第一排实体 ⇒ 切第二排的轮次列表并落到它的第 1 轮；与线上一致）。
  const onSelect = (box) => {
    if (box.kind === 'sub') {
      setActive(box.key)
      const first = box.rounds && box.rounds[0]
      setSel(first ? first.key : box.key)
      return
    }
    if (box.kind === 'main') {
      setActive('main')
      const first = boxes.rounds[0]
      setSel(first ? first.key : box.key)
      return
    }
    setSel(box.key)
  }
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <div className="lg">
              <div className="lg-body">
                <div className="lgb-all">
                  <div className="lgb-top">
                    <LogMsgBoxes
                      boxes={boxes}
                      selKey={sel}
                      onSelect={onSelect}
                      activeKey={active}
                    />
                  </div>
                  <LogRoundDetail box={cur} msgId={77} />
                </div>
              </div>
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)
