// pbdrawer-harness.jsx —— 项目浏览「右侧抽屉」（窄档）的**真 DOM** 挂载页
// 起因（用户 2026-10-22）：「aux-body 宽度如果小于 500px，在项目浏览界面 pb-tree 转成右侧抽屉，
//   选中打开文件后，自动隐藏，鼠标移动到右侧后自动打开抽屉这种效果。」
import React, { useEffect, useState } from 'react'
import { createRoot } from 'react-dom/client'
import ProjectBrowser from '../src/components/zone/aside/ProjectBrowser'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// ---- mock cppBridge：回 list_dir / read_text_file 的假数据 ----
const ENTRIES = [
  { n: 'hello.cpp', d: false, s: 120 },
  { n: 'README.md', d: false, s: 80 },
  { n: 'src', d: true, s: 0 },
]
window.cppBridge = function (cmd, a, b, c, sessionId) {
  const reqId = Number(c)
  setTimeout(() => {
    let payload = { ok: true }
    if (cmd === 'list_dir') {
      payload = { ok: true, path: '/proj', entries: ENTRIES, total: ENTRIES.length }
    } else if (cmd === 'read_text_file') {
      payload = { ok: true, text: 'hello file content', bytes: 18, truncated: false }
    }
    try {
      if (window.onCppResult) window.onCppResult({ ...payload, reqId, sessionId })
    } catch (_) { /* ignore */ }
  }, 0)
  return true
}

// 本页挂**真组件**（ProjectBrowser），只把后端通道换成 mock（window.cppBridge 回假目录）：
//   真通道要 memoc 桌面壳才有，这里要测的是**前端交互**（窄档判定 / 抽屉滑出 / 选中后自动收起）。
// 宽度可调：window.__setWidth(px) —— 测试用它切「宽档 / 窄档」。
function App() {
  const [w, setW] = useState(900)
  useEffect(() => { window.__setWidth = (v) => setW(Number(v) || 0) }, [])
  return (
    <div className="z-shell" data-theme="dark" data-layout="wide">
      {/* 辅助区（宽度 = --aux-w 的等价物，这里用内联 width/flex 定死） */}
      <div className="aux" style={{ width: `${w}px`, flex: `0 0 ${w}px` }}>
        <div className="aux-body">
          <ProjectBrowser projectId={1} projectPath="/proj" />
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<App />)
