// webBrowserBridge.js —— 内置浏览器的**原生通道**：bridge 命令 + C++ 事件订阅（真桥不可用时为空）。
import { bridgeAvailable, callGlobalBridge } from './bridge_core'

// C++ → 前端的事件订阅（window.__memocWebEvent 由 C++ 直接调）。
const handlers = new Set()

// 订阅内置浏览器事件（url / title / loading / canBack / canForward）。返回退订函数。
export function onWebBrowserEvent(fn) {
  handlers.add(fn)
  return () => handlers.delete(fn)
}

// 在 window 上挂一次派发器（C++ 调 window.__memocWebEvent(json)）。
// 幂等：重复调用只装一次（React 严格模式会双 mount）。
export function installWebBrowserEvents() {
  if (typeof window === 'undefined') return
  if (window.__memocWebEventInstalled) return
  window.__memocWebEventInstalled = true
  window.__memocWebEvent = (ev) => {
    handlers.forEach((h) => {
      try { h(ev) } catch (_) { /* 单个订阅者异常不影响其它 */ }
    })
  }
}

// 原生通道是否可用（真壳里才有 cppBridge；vite 预览没有 ⇒ 退回 iframe 模式）。
export function nativeAvailable() {
  return bridgeAvailable()
}

// 打开页面并落位：url + tabId（>0 = 在该 tab 加载并激活；<=0 = 新建 tab）+ 客户区矩形（设备像素）。
export function webOpen(url, tabId, rect) {
  return callGlobalBridge('web_open', { url, tabId, ...rect }, 8000)
}

// 切换到某个网址 tab（显示它的原生窗口，隐藏其它）。
export function webSwitch(tabId, rect) {
  return callGlobalBridge('web_switch', { tabId, ...rect }, 8000)
}

// 关闭一批网址 tab（ids 逗号分隔 —— 后端手写 JSON 解析只认字符串/数字，不认数组）。
// active = 关完后该激活哪个 tab（前端算好 ⇒ 后端跟随；0 = 全关了就都不激活）。
export function webClose(ids, active) {
  return callGlobalBridge('web_close', { ids: (ids || []).join(','), active: Number(active || 0) }, 8000)
}

// 在当前原生 browser 里加载新地址（保留窗口与历史）。
export function webLoad(url, tabId) {
  return callGlobalBridge('web_load', { url, tabId }, 8000)
}

// 导航：action = back / forward / reload（tabId = 0 ⇒ 激活的 tab）。
export function webNav(action, tabId) {
  return callGlobalBridge('web_nav', { action, tabId }, 8000)
}

// 更新落位矩形（前端轮询上报 —— CEF 不派发 JS resize，只能轮询）。
export function webRect(rect) {
  return callGlobalBridge('web_rect', rect, 8000)
}

// 隐藏原生窗口（页签切走 / 辅助区关闭时必须调，否则窗口变孤儿浮在应用上）。
export function webHide() {
  return callGlobalBridge('web_hide', {}, 8000)
}

// 读当前状态（url / title / loading / canBack / canForward）。
export function webState() {
  return callGlobalBridge('web_state', {}, 8000)
}

// 问后端要本地事件服务器信息：{ port, token }（静态文件端点 /static 也要这个令牌）。
// 没起服务（WS 关）或没桥 ⇒ 返回 null，调用方退回 file://。
export async function eventServerInfo() {
  const res = await callGlobalBridge('event_server_info', {}, 3000)
  if (!res || res.ok === false) return null
  const port = Number(res.port || 0)
  const token = String(res.ws_token || '')
  if (!(port > 0) || !token) return null
  return { port, token }
}
