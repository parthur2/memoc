// agentconv-harness.jsx —— 「点子 Agent ⇒ 对话区切到它的对话记录」的挂载页（真 Conv + 真 ConvTimeline）。
// 数据：主会话消息 + 子 Agent 条目（形状同 lib/subAgents.js）。
import React from 'react'
import { createRoot } from 'react-dom/client'
import Conv from '../src/components/zone/col/Conv'
import AgentToolBar from '../src/components/zone/col/AgentToolBar'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

const MESSAGES = [
  { id: 'm1', role: 'user', content: '帮我把这个功能做完', time: '10:00' },
  { id: 'm2', role: 'assistant', content: '收到，我先派两个子 Agent。', time: '10:01', rounds: [
    { round: 1, text: '收到，我先派两个子 Agent。', reasoning: '先拆步骤', live: false, tools: [] },
  ] },
]

// 子 Agent：① 还在跑（status 空、**还没有任何内容**）② 已结束且有对话记录。
const SUB_AGENTS = {
  10: {
    subid: 10, title: '调研竞品', status: '', toolKey: 't1-1-agent_spawn', round: 0,
    rounds: {},
  },
  11: {
    subid: 11, title: '写方案', status: 'done', toolKey: 't1-1-agent_spawn', round: 1,
    rounds: { 1: { round: 1, text: '方案初稿写完了', reasoning: '', live: false, tools: [] } },
  },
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
              <AgentToolBar subAgents={SUB_AGENTS} selAgent={selAgent} onSelect={setSelAgent} />
            </div>
            <div className="ae-body">
              <div className="page on" data-page="chat">
                <div className="ct-split">
                  <Conv
                    messages={MESSAGES}
                    feed={[]}
                    diffs={null}
                    busy={false}
                    agentName="调度者"
                    round={1}
                    subAgents={SUB_AGENTS}
                    selAgent={selAgent}
                    expandAll={false}
                  />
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
