// appbar-harness.jsx —— AppBar 拖动/双击/按钮 的 IPC 契约测试挂载页
//
// 本页不渲染整个 App（App 会拉会话/项目/HTTP 兜底，噪音大），只挂 AppBar。
import React from 'react'
import { createRoot } from 'react-dom/client'
import AppBar from '../src/components/zone/shell/AppBar'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// ---- mock cppBridge：把每条 IPC 原样记进 window.__ipcCalls ----
// callGlobalBridge 的契约：cppBridge(cmd, jsonParams, '', reqId, '__global__')，
// 之后等 window.onCppResult({sessionId, reqId, ...}) 收口。这里立刻回一个 ok:true，
// 让 pending Promise settle（否则 8s 超时会在控制台堆 rejection —— 已被 fireForget 吞，
// 但仍污染日志）。
window.__ipcCalls = []
window.cppBridge = function (cmd, a, b, c, sessionId) {
  window.__ipcCalls.push({ cmd, params: a, reqId: c, sessionId, at: performance.now() })
  const reqId = c
  const sid = sessionId
  // 异步回包：模拟真实 C++ 不会在同一个同步栈里回
  setTimeout(() => {
    try {
      if (window.onCppResult) window.onCppResult({ ok: true, reqId, sessionId: sid })
    } catch (_) { /* ignore */ }
  }, 0)
  return true
}

createRoot(document.getElementById('root')).render(
  <AppBar
    appName="memoc"
    workspace={{ name: 'ws-demo' }}
    onCommandPalette={() => { window.__paletteClicked = (window.__paletteClicked || 0) + 1 }}
    onToggleRail={() => { window.__railToggled = (window.__railToggled || 0) + 1 }}
    railOpen
    onToggleTheme={() => { window.__themeToggled = (window.__themeToggled || 0) + 1 }}
  />
)

// 动机（D53 用户质疑"为什么不能做测试？playwright不行吗？"）：
//   真桌面壳里 AppBar 的行为 = "发哪些 IPC、什么顺序、什么载荷"。这一层**完全可以在
//   普通 Chromium 里验证** —— 只要把 window.cppBridge 换成记录器，再用 Playwright 合成
//   鼠标事件即可。测不到的只有「窗体真的移动了」那一段，那段在 D58 方案D 后 =
//   系统 SC_MOVE 模态循环（真机探针验证，见 doc/appbar-drag-test-2026-10-11.md §D58
//   落地）；旧 _test/window_drag（mock Win32 手写限位）已随逐帧方案退役删除。
//   两头合起来 = 链路两端各有测试。
//
