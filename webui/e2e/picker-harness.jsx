// picker-harness.jsx —— 项目选择器（ProjectPickerModal）的 IPC 契约测试挂载页
//
// 与 appbar-harness.jsx 同款套路：把 window.cppBridge 换成记录器，Playwright 合成点击。
import React from 'react'
import { createRoot } from 'react-dom/client'
import ProjectPickerModal from '../src/components/zone/overlays/ProjectPickerModal'
import '../src/styles/zone.scss'

// ---- mock cppBridge：记录 IPC + 按脚本回包 ----
// window.__pickResult = pick_folder 的回包 path（默认选中目录）；置 null 模拟用户取消。
window.__ipcCalls = []
window.__pickResult = 'D:\\work\\demo-project'
window.cppBridge = function (cmd, a, b, c, sessionId) {
  window.__ipcCalls.push({ cmd, params: a, reqId: c, sessionId, at: performance.now() })
  const reqId = c
  const sid = sessionId
  setTimeout(() => {
    try {
      const path = window.__pickResult
      const payload = (cmd === 'pick_folder') ? { ok: true, path } : { ok: true }
      if (window.onCppResult) window.onCppResult({ ...payload, reqId, sessionId: sid })
    } catch (_) { /* ignore */ }
  }, 0)
  return true
}

const PROJECTS = [
  { project_id: 1, display_name: 'memoc', path: 'D:/ai/ai/memoc', session_count: 8 },
  { project_id: 2, display_name: 'demo', path: 'C:/code/demo', session_count: 2 },
]

createRoot(document.getElementById('root')).render(
  <ProjectPickerModal
    open
    projects={PROJECTS}
    onPick={(p) => { window.__picked = p }}
    onAdd={(payload) => { window.__added = payload }}
    onClose={() => { window.__closed = true }}
  />
)

// 验证的正是 2026-10-14 拍板的新增项目链路：
//   「新增项目」按钮 → pick_folder（原生目录对话框，此处用假 bridge 模拟回包）
//   → 名称确认面板（目录名预填、可改）→ 确认添加 → onAdd({ path, displayName, alsoCreate })。
// 真实 IFileDialog 那一段在 C++ cmdPickFolder（真壳验证）；本页测「前端发什么、怎么收」。
