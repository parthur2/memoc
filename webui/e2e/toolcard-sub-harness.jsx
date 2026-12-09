// toolcard-sub-harness.jsx —— 调度工具卡（agent_invoke / agent_spawn）+ 子 Agent 节点的**真 DOM** 挂载页
//
// 挂**真组件** ToolCard 与 SubAgentTimeline（不复制渲染逻辑）；暴露 window.__tc 供 Playwright 展开/切换。
import React from 'react'
import { createRoot } from 'react-dom/client'
import ToolCard from '../src/components/zone/col/ToolCard'
import { SubAgentTimeline } from '../src/components/shared/ConvTimeline'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 调度工具卡（agent_invoke）：带轮次/token/速度徽标、悬浮 note、入参、子 Agent 节点。
// is_scheduler = 后端给的「本工具会派生子 Agent」标记（前端据此裁剪卡体、画子 Agent 区）。
const invokeRow = {
  key: 'r1-1',
  name: 'agent_invoke',
  is_scheduler: true,
  ok: true,
  running: false,
  round: 1,
  step: 1,
  target: '整理测试报告',
  summary: '整理测试报告',
  note: '把测试结果整理成报告',
  params: ['{"title":"整理测试报告","message":"把测试结果整理成报告"}'],
  out: '已整理完成',
  err: '',
  ms: 1200,
  plus: '',
  minus: '',
}

// 调度工具卡（agent_spawn）：同样不该显示「入参」与返回 JSON。
const spawnRow = {
  ...invokeRow,
  key: 'r1-3',
  name: 'agent_spawn',
  target: '并行三个子 Agent',
  summary: '并行三个子 Agent',
  params: ['{"tasks":[{"title":"并行三个子 Agent"}]}'],
  out: '{"ok":true,"subids":[10,11,12]}',
}

// 非调度工具卡（file_write）：**不该**有「展开全部」，但入参与输出照常显示。
const fileRow = {
  ...invokeRow,
  key: 'r1-2',
  name: 'file_write',
  is_scheduler: false,
  target: 'D:/tmp/out.txt',
  summary: 'D:/tmp/out.txt',
  note: '',
}

// agent_invoke 挂的子 Agent（两轮：token 与速度逐轮不同 ⇒ 卡头显示合计与加权速度）。
const invokeSubs = [
  {
    subid: 9,
    title: '子 Agent #9',
    status: '完成',
    toolKey: 'r1-1',
    rounds: {
      1: { round: 1, text: '子 Agent 的正文', reasoning: '子 Agent 的思考', live: false, tools: [], tokens: 8200, tps: 45.6 },
      2: { round: 2, text: '子 Agent 的续写', reasoning: '', live: false, tools: [], tokens: 4100, tps: 42 },
    },
  },
]

// agent_spawn 挂的两个子 Agent（卡头显示两者合计）。
const spawnSubs = [
  {
    subid: 10,
    title: '子 Agent #10',
    status: '完成',
    toolKey: 'r1-3',
    rounds: {
      1: { round: 1, text: '', reasoning: '', live: false, tools: [], tokens: 1000, tps: 30 },
    },
  },
  {
    subid: 11,
    title: '子 Agent #11',
    status: '完成',
    toolKey: 'r1-3',
    rounds: {
      1: { round: 1, text: '', reasoning: '', live: false, tools: [], tokens: 3000, tps: 50 },
    },
  },
]

function Harness() {
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <ToolCard
              row={invokeRow}
              subNode={<SubAgentTimeline subs={invokeSubs} />}
              subs={invokeSubs}
              expandAll={false}
              onExpandAll={() => {}}
            />
            <ToolCard row={fileRow} expandAll={false} onExpandAll={() => {}} />
            <ToolCard
              row={spawnRow}
              subNode={<SubAgentTimeline subs={spawnSubs} />}
              subs={spawnSubs}
              expandAll={false}
              onExpandAll={() => {}}
            />
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)
