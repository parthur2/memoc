// attention（ui_event.h::encodeAttention）的 sound=true ⇒ 响一声提示音。
// 用 Web Audio 合成短促「嘀」声（无需任何权限）；浏览器不支持 AudioContext 时静默返回 false。
// 不用 Notification 主动申请权限（弹窗打扰）；仅在**已授权**时顺带发一条系统通知。
export function attentionBeep() {
  try {
    const Ctx = window.AudioContext || window.webkitAudioContext
    if (!Ctx) return false
    const ctx = new Ctx()
    const o = ctx.createOscillator()
    const g = ctx.createGain()
    o.connect(g); g.connect(ctx.destination)
    o.type = 'sine'; o.frequency.value = 880; g.gain.value = 0.05
    o.start()
    setTimeout(() => { try { o.stop(); ctx.close() } catch (_) { /* ignore */ } }, 160)
    return true
  } catch (_) { return false }
}
export function attentionNotice(text) {
  try {
    if (typeof window.Notification === 'function' && window.Notification.permission === 'granted') {
      // eslint-disable-next-line no-new
      new window.Notification('memoc', { body: text })
    }
  } catch (_) { /* ignore */ }
}
