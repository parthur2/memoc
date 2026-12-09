// vlist-harness.jsx —— 虚拟消息列表的真 DOM 挂载页（变高消息 + 定高滚动容器）
// 挂**真组件** VirtualMsgList（不复制虚拟化逻辑）；消息高度各不相同（模拟真实长短不一）。
import React, { useEffect, useRef, useState } from 'react'
import { createRoot } from 'react-dom/client'
import VirtualMsgList from '../src/components/shared/VirtualMsgList'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 消息条数（远大于虚拟窗口 ⇒ 能看出「只挂了一小段」）。
export const COUNT = 200
// 滚动容器高度（定高 ⇒ 窗口大小可预期）。
export const VIEW_H = 400

// 造 N 条高度不同的消息（40~220px）。
export function makeItems(n = COUNT) {
  return Array.from({ length: n }, (_, i) => ({
    id: `m${i}`,
    h: 40 + (i % 7) * 30,
    extra: 0,
  }))
}

function Harness() {
  const scrollRef = useRef(null)
  const apiRef = useRef(null)
  const [items, setItems] = useState(() => makeItems())
  useEffect(() => {
    // 给测试用的操作口（不复制组件内部逻辑，只是把 props 回调暴露出去）。
    window.__vl = {
      count: () => items.length,
      grow: (idx, extra) => setItems((prev) => prev.map(
        (it, i) => (i === idx ? { ...it, extra } : it))),
      scrollToId: (id) => { if (apiRef.current) apiRef.current.scrollToId(id) },
      // 当前被 ResizeObserver 观察着的条目 id（核对「观察集合没随滚动膨胀」）。
      observedIds: () => apiRef.current?.observedIds?.() || [],
    }
  }, [items])
  // 模拟真程序的「打开会话 ⇒ 滚到底部」（真程序里是 syncConvScroll 干的）。
  useEffect(() => {
    const el = scrollRef.current
    if (el) el.scrollTop = el.scrollHeight
  }, [])
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <div className="vscroll" ref={scrollRef}
              style={{ height: `${VIEW_H}px`, overflowY: 'auto', border: '1px solid #333' }}>
              <div className="wrap" style={{ maxWidth: 'none' }}>
                <VirtualMsgList
                  items={items}
                  scrollRef={scrollRef}
                  onApi={(api) => { apiRef.current = api }}
                  renderItem={(it) => (
                    <div className="vmock"
                      style={{ height: `${it.h + it.extra}px`, background: '#222', color: '#ddd' }}>
                      {it.id}
                    </div>
                  )}
                />
              </div>
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)

window.__vlConst = { count: COUNT, viewH: VIEW_H }
