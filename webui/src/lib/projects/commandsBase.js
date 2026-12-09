// projects/commandsBase.js —— 命令层共享底座：真实 IPC ↔ dev mock 的分派与失败判定。
// 每条命令的 C++ 实现：src/midware/project/project_bridge.cpp（命令名见文件头命令表）。
// 重读命令走后台线程 ⇒ 超时放宽到 HEAVY_LOAD_TIMEOUT_MS。

import { bridgeAvailable, callGlobalBridge } from '../bridge'
import { mockBridge } from './mock'

// 重读命令（list_projects / list_sessions_db / load_session_*）走后端后台线程：
// DB 读 + JSON 拼装不再占 UI 线程 ⇒ 主程序不卡，代价是回包可能比默认 8s 慢 ⇒ 超时放宽。
export const HEAVY_LOAD_TIMEOUT_MS = 60000

// 两条路径，一个判据（bridgeAvailable()）：
//   · memoc 桌面壳内（window.cppBridge 存在）→ 真实 IPC，走 callGlobalBridge；
//   · 浏览器 dev 预览（vite dev / 无壳）→ mockBridge（本地假数据）—— 只为让 UI 骨架可预览；
export async function callOrMock(cmd, params, mock, timeoutMs) {
  // mock 只为让 UI 骨架在浏览器里可预览；它不写任何库，行为与真实路径的差别在各命令注释里写明。
  if (bridgeAvailable()) return callGlobalBridge(cmd, params, timeoutMs)
  return mock()
}

// 失败一律抛 Error（带 C++ 回的 msg），让调用方 catch 后 showToast —— 不静默吞。
export function throwIfFailed(res, cmd) {
  if (res && typeof res === 'object' && res.ok === false) {
    const err = new Error(res.msg || `${cmd} 失败`)
    err.reason = res.reason
    err.project_count = res.project_count
    err.bridge = res
    throw err
  }
  return res
}
