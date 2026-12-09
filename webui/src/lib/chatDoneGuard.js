// chatDoneGuard.js —— chat_start 收口等待的「空闲超时」闸门（独立模块，便于单测）。
// 🔴 为什么必须是**空闲**超时而不是**总**超时（用户 2026-10-25 报障）：
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const IDLE_ACTION = { RENEW: 'renew', FAIL: 'fail' }

// 静默超时后的处置：后端已 idle ⇒ 通道断了（立即失败）；还在跑 / 状态查不到 ⇒ 续期继续等。
// renewals 到达上限 ⇒ 判失败（防「后端永远 running」把界面永久挂死）。
export function decideIdleAction(status, renewals, maxRenewals) {
  if (status === 'idle') return IDLE_ACTION.FAIL
  if (renewals >= maxRenewals) return IDLE_ACTION.FAIL
  return IDLE_ACTION.RENEW
}

// 空闲闸门：arm() 重新计时（收到任何事件就调），stop() 取消。
// opts: { timeoutMs, maxRenewals, confirmMs, checkStatus, onFail }
//   checkStatus() → Promise<{status}>；onFail(status) → 收口失败回调。
export function createIdleGuard(opts) {
  const timeoutMs = opts.timeoutMs || 600000
  const maxRenewals = opts.maxRenewals == null ? 10 : opts.maxRenewals
  const confirmMs = opts.confirmMs == null ? 1500 : opts.confirmMs
  const checkStatus = opts.checkStatus
  const onFail = opts.onFail
  let timer = 0
  let renewals = 0
  let stopped = false
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms))
  const statusOf = async () => {
    try {
      const res = await checkStatus()
      return (res && res.status) || ''
    } catch (_) {
      return ''
    }
  }
  const stop = () => {
    stopped = true
    if (timer) { clearTimeout(timer); timer = 0 }
  }
  const arm = () => {
    if (stopped) return
    if (timer) clearTimeout(timer)
    timer = setTimeout(fire, timeoutMs)
  }
  async function fire() {
    timer = 0
    if (stopped) return
    let status = await statusOf()
    if (status === 'idle') {
      // 🔴 单次 idle 可能是「finish 事件还在路上」的竞态（后端先置 idle 再推 finish）
      //   ⇒ 隔 confirmMs 再确认一次，连续两次 idle 才判「通道断了」。
      await sleep(confirmMs)
      if (stopped) return
      status = await statusOf()
    }
    if (decideIdleAction(status, renewals, maxRenewals) === IDLE_ACTION.FAIL) {
      stop()
      onFail(status)
      return
    }
    renewals += 1
    arm()
  }
  return { arm, stop, renewals: () => renewals }
}
