// statusbar-harness.jsx —— Z1 StatusBar 的**真 DOM** 契约测试挂载页
// 本页只挂 StatusBar（不渲染整个 App —— App 会拉会话/项目/HTTP 兜底，噪音大），
// 每个用例一个 .case 容器，用 data-case 区分 ⇒ 测试能逐个取 .ae-meta 的文本。
import React from 'react'
import { createRoot } from 'react-dom/client'
import StatusBar from '../src/components/zone/col/StatusBar'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

const base = {
  model: 'mock-model',
  round: 2,
  maxRounds: 5,
  feed: [{ key: 'a' }, { key: 'b' }],
  chars: 120,
  tps: 0,
}

createRoot(document.getElementById('root')).render(
  <div>
    <div className="case" data-case="tps">
      <StatusBar
        session={{ id: 'conv-abcdef123456', title: '有速率的会话' }}
        model={{ ...base, tps: 42.13 }}
        elapsed={1234}
        busy
        agentName="main"
      />
    </div>
    <div className="case" data-case="notps">
      <StatusBar
        session={{ id: 'conv-9999', title: '没有速率的会话' }}
        model={{ ...base, round: 0, feed: [], chars: 0, tps: 0 }}
        elapsed={0}
        busy={false}
      />
    </div>
    <div className="case" data-case="progress">
      <StatusBar
        session={{ id: 'conv-7777', title: '有进度的会话' }}
        model={{ ...base, tps: 12.5, progress: { label: '抓取中', cur: 3, total: 10 } }}
        elapsed={2500}
        busy
      />
    </div>
  </div>
)

//
// 动机（用户 2026-10-22）：
//   「ae-topbar 里面 把中断本轮的按钮去掉，conversationid,projectid 也去掉。
//     ae-meta 里面 增加 每秒 x token 信息。」
//
// 三个用例分别覆盖：
//   tps     —— 有速率（tps=42.13）⇒ meta 里出现 "42.1 tok/s"
//   notps   —— 无速率（tps=0）⇒ meta 里**不出现** tok/s（不许拿字符数冒充 token）
//   progress—— 长任务进度 + 速率**各占一格**（不是同一件事）
