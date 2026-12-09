// convscroll-harness.jsx —— 对话区滚动跟随 /「跳到最新消息」按钮 的**真 DOM** 挂载页
//
// 挂**真组件** Conv（不复制渲染逻辑）+ 暴露两个控制给 Playwright：push = 流式增量（条数不变）/ addMsg = 新消息。
import React from 'react'
import { createRoot } from 'react-dom/client'
import { useEffect, useState } from 'react'
import Conv from '../src/components/zone/col/Conv'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

const FILLER = '这是助手正在吐的正文内容。'.repeat(200)

function seedMessages() {
  return [
    { id: 'm1', role: 'user', content: '第一条提问', time: '10:00:00' },
    { id: 'm2', role: 'assistant', content: FILLER, time: '10:00:01' },
  ]
}

// 虚拟化路径的种子：条数 > VIRTUAL_MIN(60) ⇒ Conv 走 VirtualMsgList（另一套滚动逻辑）。
// 🔴 高度必须**不等**：估高是「第一批实测的均值」⇒ 全都等高时估得准、误差为 0，
//    真实会话里长短消息混排 ⇒ 未挂载那条用估高 ⇒ 误差累积 ⇒ 总高偏 ⇒ 真实底部被甩出视口。
function seedManyMessages(n) {
  return Array.from({ length: n }, (_, i) => ({
    id: 'v' + i,
    role: i % 2 === 0 ? 'user' : 'assistant',
    content: FILLER.slice(0, 300 + ((i * 977) % 2600)),
    time: '10:00:00',
  }))
}

function Harness() {
  const [messages, setMessages] = useState(seedMessages)
  useEffect(() => {
    window.__conv = {
      // 流式增量：同一条消息的正文变长（条数不变）。
      push: (n) => setMessages((prev) => {
        const next = prev.slice()
        const last = next[next.length - 1]
        next[next.length - 1] = { ...last, content: last.content + '增量'.repeat(n) }
        return next
      }),
      // 新消息：条数变多。
      addMsg: () => setMessages((prev) => prev.concat([
        { id: 'm' + (prev.length + 1), role: 'assistant', content: FILLER, time: '10:00:02' },
      ])),
      // 虚拟化路径：一次塞 n 条（> VIRTUAL_MIN）⇒ Conv 改走 VirtualMsgList。
      seedMany: (n) => setMessages(seedManyMessages(n)),
      reset: () => setMessages(seedMessages()),
    }
  }, [])
  return (
    // 走**真实 DOM 链**（.z-shell › .z-body › .main › .col › .conv）：
    // .conv/.scroll 的样式都挂在 .z-shell 作用域下（见 styles/zone-bands.scss），
    // 自己造个容器 ⇒ 样式不生效 ⇒ 量到的滚动几何是假的。
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <Conv messages={messages} feed={[]} busy agentName="助手" />
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)
