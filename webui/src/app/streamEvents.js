// webui/src/app/streamEvents.js —— 流式事件的统一处理（页面内发起 / 刷新后接管 共用一份）。
// 抽出成独立模块的原因：runRound（用户发起一轮）与 reattachRun（刷新后接管一个还在跑的会话）
// 的事件语义必须逐字一致 —— 两处各写一份必然漂移（2026-10-25 续接方案）。
import { extractDoneContent } from '../lib/bridge'

// content 事件：正文按轮分段入队（工具卡能回到它那一轮）。
function applyContentEvent(ctx, sid, ev) {
  // round（ev.r）= 该段正文所属的执行轮 ⇒ 正文按轮分段，工具卡能回到它那一轮。
  ctx.queueDelta(sid, ev.text ?? '', ev.r)
}

// reasoning 事件：思考内容附到本轮流式助手消息的 reasoning 字段（与 content 并行累加）。
function applyReasoningEvent(ctx, sid, ev) {
  // 思考「显示但默认折叠」：附到本轮流式助手消息的 reasoning 字段（与 content 并行累加）。
  const mid = ctx.streamRef.current.get(sid)?.messageId
  if (mid != null && ev.text) {
    ctx.dispatch({ type: 'appendReasoning', sid, messageId: mid, delta: ev.text, round: ev.r })
  }
  // eslint-disable-next-line no-console
  console.debug('[chat:reasoning]', { len: (ev.text || '').length })
}

// tool 事件：该轮只有工具调用、没有正文/思考时，也要给它留一个位置（否则工具卡无处可挂）。
function applyToolEvent(ctx, sid, ev) {
  // 该轮只有工具调用、没有正文/思考时，也要给它留一个位置（否则工具卡无处可挂）。
  const mid = ctx.streamRef.current.get(sid)?.messageId
  if (mid != null && ev.r) {
    ctx.dispatch({ type: 'touchRound', sid, messageId: mid, round: ev.r })
  }
  // eslint-disable-next-line no-console
  console.debug(`[chat:${ev.t}]`, ev)
}

// round 事件：轮结束带该轮 token 用量明细 ⇒ 轮次徽标能显示本轮上下文占用。
function applyRoundEvent(ctx, sid, ev) {
  // 轮结束事件带该轮 token 用量明细 ⇒ 轮次徽标能显示本轮上下文占用。
  const mid = ctx.streamRef.current.get(sid)?.messageId
  if (mid != null && ev.phase === 'end' && ev.usage && ev.r) {
    ctx.dispatch({ type: 'setRoundUsage', sid, messageId: mid, round: ev.r, usage: ev.usage })
  }
}

// log 事件：只留痕（不产生界面状态）。
function applyLogEvent(ev) {
  // eslint-disable-next-line no-console
  console.debug(`[chat:${ev.t}]`, ev)
}

// error 事件：busy / error ⇒ 记错误文案与原因（finish 之前补发的 uipc error）。
function applyErrorEvent(st, ev) {
  // busy / error：chat_assemble 在 finish 之前补发一条 uipc error 携带 errMsg。
  st.doneReason = 'error'
  st.doneErrText = ev.text || ''
  // eslint-disable-next-line no-console
  console.debug('[chat:error]', ev)
}

// finish 事件：本轮收口（关流 + 撤停止标记 + 通知外层重拉库内日志）。
function applyFinishEvent(ctx, sid, st, ev) {
  st.doneSeen = true
  // finish 无 reason 字段：ok=false 且此前没有 error 事件 ⇒ 判定为「取消」。
  if (ev.ok === false && !st.doneErrText) st.doneReason = 'cancelled'
  st.doneAcc = ctx.closeStream(sid, extractDoneContent(ev) || ctx.streamAcc(sid))
  ctx.stopRequestsRef.current.delete(sid)
  // 本轮收口 ⇒ 让外层重拉一次库内日志（层级树是**库里的快照**，跑完才有这一轮）。
  if (ctx.onRunFinished) ctx.onRunFinished(sid)
}

// F2 兜底轮询的「能不能停」判定：**只有 finish 才停**（其余事件只说明主通道还活着）。
// 🔴 旧实现收到任意一条事件就停轮询 ⇒ 一条 idle/日志帧就把兜底打死；刷新后接管时 finish
//    落在补发窗口外 ⇒ 前端永远收不到 finish ⇒ 「中断本轮」按钮永久卡住（2026-10-25 报障）。
export function shouldStopFallbackPoll(ev) {
  return !!ev && ev.t === 'finish'
}

// 建一个「流式上下文」：持有一轮流的状态，handle(ev) 消化一条 uipc 事件。
// ctx: { sid, dispatch, streamRef, queueDelta, closeStream, streamAcc, stopRequestsRef,
//        clearPollTimer, pollStateRef, onRunFinished }
export function createStreamRun(ctx) {
  const { sid } = ctx
  // 本轮的收口状态（发起方与接管方都要读：doneSeen 决定后续事件是否忽略）。
  const st = { doneSeen: false, doneReason: '', doneErrText: '', doneAcc: '' }

  // 消化一条事件。返回 true = 这一轮已收口（后续事件一律忽略）。
  function handle(ev) {
    // finish 是终态；其后的 idle 等事件一律忽略
    if (st.doneSeen) return true
    // F2 兜底轮询：收到事件只**重置空闲计数**（主通道还活着）；**只有 finish 才停轮询**。
    const ps = ctx.pollStateRef.current.get(sid)
    if (ps) ps.idleCount = 0
    if (shouldStopFallbackPoll(ev)) ctx.clearPollTimer(sid)
    switch (ev.t) {
      case 'content':   applyContentEvent(ctx, sid, ev); break
      case 'reasoning': applyReasoningEvent(ctx, sid, ev); break
      case 'tool':      applyToolEvent(ctx, sid, ev); break
      case 'round':     applyRoundEvent(ctx, sid, ev); break
      case 'log':       applyLogEvent(ev); break
      case 'error':     applyErrorEvent(st, ev); break
      case 'finish':    applyFinishEvent(ctx, sid, st, ev); break
      case 'idle':
      default:
        break
    }
    return st.doneSeen
  }

  return { state: st, handle }
}
