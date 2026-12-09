// agentbar-harness.jsx —— 对话页右上角「Agent 工具栏」的真 DOM 挂载页。
// 挂**真组件** TabBar + AgentToolBar（真样式），数据是 lib/subAgents.js 的形状。
import React from 'react'
import { createRoot } from 'react-dom/client'
import TabBar from '../src/components/zone/col/TabBar'
import AgentToolBar from '../src/components/zone/col/AgentToolBar'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 子 Agent 字典（形状同 lib/subAgents.js：{ [subid]: 条目 }）。
// ① 号还在跑（status 空）② 号还在跑（status='running'）③ 号已结束（status='done'）④ 号失败。
const SUB_AGENTS = {
  10: { subid: 10, title: '调研竞品', status: '', toolKey: 't1-1-agent_spawn', round: 1, rounds: {} },
  11: { subid: 11, title: '写方案', status: 'running', toolKey: 't1-1-agent_spawn', round: 1, rounds: {} },
  12: { subid: 12, title: '测试验证', status: 'done', toolKey: 't2-1-agent_spawn', round: 2, rounds: {} },
  13: { subid: 13, title: '文档整理', status: 'failed', toolKey: 't2-1-agent_spawn', round: 2, rounds: {} },
}

function Harness() {
  const [selAgent, setSelAgent] = React.useState('main')
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <div className="ae-tabs" role="tablist">
              <button role="tab" className="tab on">对话</button>
              <button role="tab" className="tab">日志<span className="num">8</span></button>
              <span className="sp" />
              <AgentToolBar
                subAgents={SUB_AGENTS}
                selAgent={selAgent}
                onSelect={setSelAgent}
              />
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)
