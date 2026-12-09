// webui/src/app/useAppChat.js —— 发送链路（队列化）/ 每轮事件订阅 / F2 兜底轮询 / handleStop / handleNewChat。
// 口径（用户原话）：会话空闲 ⇒ 队首立即消费（一条 = 一轮）；会话忙 ⇒ 只入队，不追加气泡、不发 chat_start。
// 🔴 **队列的消费调度在后端**（src/midware/chat/queue_pump.cpp）：本轮收口后后端自动起下一轮；前端只负责入队与显示。
import { useRef } from 'react'
import { reply } from '../lib/chatAgent'
import { onChatEvent, bridgeChatCancel, bridgeChatStatus } from '../lib/bridge'
import { createSession as createSessionAction } from '../lib/sessions'
// 流式事件的统一处理（发起方 runRound 与接管方 reattachRun 共用一份，见 app/streamEvents.js）。
import { createStreamRun } from './streamEvents'
// WS 传输层：接管一个在跑的会话时，让服务端把当前轮的事件补发回来。
import { wsResumeFrom } from '../lib/wsTransport'
// 三块独立模块（App.jsx 保持 30 KB 红线）：消息工厂 / 流式缓冲 / 命令面板命令表。
// 全部与组件状态解耦 —— 前两者是纯函数，后者只吃传进去的动作。
import { userMsg, assistantMsg } from '../lib/appMessages'
import { showToast } from '../lib/toast'
import { SEND_MODE_DIRECT, buildDirectSendOptions, decideSendMode, splitQueueRows, stopInsertFeedback } from '../lib/queueSend'

// —— 发送：会话空闲 **且** 队列里没有待发普通项 ⇒ 直接发送（不入队）；否则入队排队 ——
// 🔴 口径（用户原话）：已有消息队列 ⇒ 排队；消息队列为空 ⇒ 直接发送。直接发送不入队 ⇒
//    messagequeuelist 只在真正排队时才有行。editId > 0 ⇒ 编辑队列项（覆盖原项，不新增）。
async function sendMessageImpl(ctx, text, images, editId, sidHint, runRound) {
  // sidHint：草稿刚物化时 stateRef 里的 active 可能还没更新 ⇒ 调用方可把真 sid 传进来。
  const t = (text || '').trim()
  if (!t) return
  ctx.setInterruptDismissed(false)
  const sid = await ensureSendSessionImpl(ctx, sidHint)
  if (!sid) return
  const busy = !!ctx.stateRef.current.sessions[sid]?.typing
  if (editId) {
    await editQueueItemImpl(ctx, sid, t, editId, busy)
    return
  }
  await sendOrQueueImpl(ctx, sid, t, images, busy, runRound)
}

// 编辑队列项：覆盖原项文本（不新增一条）。它本来就在队列里 ⇒ 仍是排队语义。
async function editQueueItemImpl(ctx, sid, t, editId, busy) {
  const { onQueueEditApplied, patchDraft, refreshQueue, updateQueueItem } = ctx
  try {
    await updateQueueItem(sid, editId, t)
    if (onQueueEditApplied) onQueueEditApplied()
  } catch (e) {
    // 编辑失败 ⇒ 原项文本没变，用户改的内容不能丢：回填输入框 + 如实报错。
    showToast(`更新队列项失败：${e?.message || e}`)
    if (patchDraft) patchDraft(sid, { text: t })
    return
  }
  await refreshQueue(sid, { silent: true })
  if (!busy) await onRoundIdleImpl(ctx, sid)
}

// 新消息：会话空闲 **且** 队列里没有待发普通项 ⇒ 直接发送（**不入队**）；
// 否则（会话忙 / 队列非空 / 队列状态查不到）⇒ 入队排队。
async function sendOrQueueImpl(ctx, sid, t, images, busy, runRound) {
  const { currentModelId, enqueueText, peekQueue, refreshQueue } = ctx
  const peek = await peekQueue(sid)
  const { pending, inserts } = splitQueueRows(peek.rows)
  const mode = decideSendMode({
    busy,
    peekOk: peek.ok,
    pendingCount: pending.length,
    lastFailed: peek.lastFailed,
  })
  if (mode === SEND_MODE_DIRECT) {
    // 直接发送：顺带把「插入项」消费掉（它们搭不到队首普通项的便车）。
    await runRound(sid, t, images, buildDirectSendOptions(inserts))
    return
  }
  try {
    await enqueueText(sid, t, currentModelId(sid))
    // 🔴 队列协议没有图片字段：忙时带的图进不了队列 ⇒ 如实说出来，不假装带上了。
    if (busy && images.length) showToast('会话忙时只排队文本，图片不随队列入队')
  } catch (e) {
    // 入队失败（后端命令未实现 / 会话还没落库）⇒ **不吞掉用户的消息**：
    // 这条直接跑一轮（不进队列），并如实说明「队列不可用」。
    showToast(`消息队列不可用（该消息直接发送）：${e?.message || e}`)
    await runRound(sid, t, images, {})
    return
  }
  await refreshQueue(sid, { silent: true })
  // 闲 ⇒ 请后端看一眼队列（后端起队首那一条）；忙 ⇒ 等当前轮收口后由后端自动消费。
  if (!busy) await onRoundIdleImpl(ctx, sid)
}

// 发送目标 sid：没有 active 会话（首屏 race / 全删空）就建一个。
async function ensureSendSessionImpl(ctx, sidHint) {
  const { dispatch, setRailRefreshTick, stateRef } = ctx
  // 始终读最新 state（避免 stale）
  const cur = stateRef.current
  let sid = sidHint || cur.activeSessionId
  if (!sid || !cur.sessions[sid]) {
    // 没有 active（首屏 race / 全删空）就建一个
    const res = await createSessionAction({
      dispatch,
      get state() { return stateRef.current },
      makeActive: true,
    })
    if (!res) return
    sid = res
    // Rail 独立 store ⇒ 通知它重拉，左栏才有这条会话行
    setRailRefreshTick((v) => v + 1)
  }
  return sid
}

// —— 会话变空闲时的同步动作（队列调度归后端，前端只请后端看一眼 + 对账）——
// ① 请后端消费队首（后端决定起哪条、起几轮）；② 刷待发面板；③ 对账（后端已起新一轮 ⇒ 接管它）。
async function onRoundIdleImpl(ctx, sid) {
  if (!sid) return
  const { pumpQueue, reconcileSession, refreshQueue } = ctx
  if (pumpQueue) await pumpQueue(sid)
  if (refreshQueue) await refreshQueue(sid, { silent: true })
  if (reconcileSession) await reconcileSession(sid)
}

// F2 兜底判死后的收口：撤占位 + 收打字态。
// quiet=true（用户已点中断）⇒ 不弹错误气泡；其余情况给聊天区补一条 error 气泡，
// 明确告诉用户事件通道死了，不要静默卡住。
function forceCloseRun(ctx, sid, quiet) {
  const { closeStream, dispatch, stateRef, stopRequestsRef, streamRef } = ctx
  if (!stateRef.current.sessions[sid]) return
  const msgId = streamRef.current.get(sid)?.messageId
  closeStream(sid, '')
  if (msgId != null) dispatch({ type: 'removeMessage', sid, messageId: msgId })
  if (!quiet) {
    dispatch({ type: 'appendMessage', sid, message: assistantMsg('事件通道无响应，请重试或刷新') })
  }
  dispatch({ type: 'setTyping', sid, typing: false })
  stopRequestsRef.current.delete(sid)
  // 🔴 这里**故意不请后端消费队列**：判死 = 事件通道已断 ⇒ 新起的一轮同样收不到事件 ⇒
  //    再判死 ⇒ 再请后端起 ⇒ 无限递归。出路：后端在 run 收口时自己会消费队列；
  //    用户下一次交互（发消息 / 切会话 / 刷新）也会请后端看一眼 ⇒ 队列照样被消费。
}

// —— F2 兜底轮询：每 2s 问一次后端「这一轮还在跑吗」——
// 连续 N 次 idle 且期间一个事件都没收到 ⇒ 判定主通道挂死 ⇒ 收尾。
// 发起方（runRound）与接管方（reattachRun）共用这一份实现。
function startPollTimerImpl(ctx, sid) {
  const { clearPollTimer, pollStateRef, pollTimerRef, stopRequestsRef } = ctx
  const POLL_INTERVAL_MS = 2000
  const POLL_IDLE_THRESHOLD = 5
  pollStateRef.current.set(sid, { idleCount: 0 })
  // Only drop THIS sids stale timer; never touch other sessions.
  pollTimerRef.current.set(sid, setInterval(() => {
    const ps = pollStateRef.current.get(sid)
    if (!ps) return
    bridgeChatStatus(sid).then((res) => {
      const st2 = pollStateRef.current.get(sid)
      if (!st2) return
      const status = res?.status
      if (status === 'running' || status === 'cancelling') {
        // 正常在跑 / 取消中：视作通道活着，重置空闲计数
        st2.idleCount = 0
      } else if (status === 'idle') {
        st2.idleCount++
        if (st2.idleCount >= POLL_IDLE_THRESHOLD) {
          clearPollTimer(sid)
          pollStateRef.current.delete(sid)
          forceCloseRun(ctx, sid, stopRequestsRef.current.has(sid))
        }
      }
    }).catch(() => { /* 兜底通道自身失败一律静默 —— 不打断用户 */ })
  }, POLL_INTERVAL_MS))
}

// 刷新后接管的收口：那一轮已经结束 ⇒ 撤占位 + 收打字态 + 退订（库里那份就是最终稿）。
function cleanupTakeover(ctx, sid, off) {
  const { closeStream, dispatch, reattachOffs, streamRef } = ctx
  const mid = streamRef.current.get(sid)?.messageId
  closeStream(sid, '')
  if (mid != null) dispatch({ type: 'removeMessage', sid, messageId: mid })
  dispatch({ type: 'setTyping', sid, typing: false })
  if (off) off()
  reattachOffs.current.delete(sid)
}

// —— 接管一个「还在跑」的会话（页面刷新后打开它时用）——
//   ⇒ 补发回来的正文直接填进占位消息 ⇒ 刷新后看到的对话是连续的，不是半截。
//   🔴 幂等：已经在流里（streamRef 有该 sid）⇒ 不重复接管（否则会出现两条占位消息）。
function reattachRunImpl(ctx, sid) {
  //   场景：F5 刷新 ⇒ 本页内存里的流式上下文全丢，但后端那一轮还在跑。
  //   做法：建一条新的流式占位消息 + 订阅事件 + 让服务端把**当前轮**的事件补发回来
  //        （wsResumeFrom；补发只交给接管方 ⇒ 运行态面板不会因重放而翻倍）。
  const { clearPollTimer, dispatch, onRunFinished, pollStateRef, queueDelta, reattachOffs, startPollTimer, stateRef, stopRequestsRef, streamAcc, streamRef } = ctx
  if (!sid) return false
  if (streamRef.current.has(sid)) return false
  if (!stateRef.current.sessions[sid]) return false
  const streamMsg = assistantMsg('')
  streamRef.current.set(sid, { messageId: streamMsg.id, buf: '', bufRound: 0, rafId: 0, acc: '' })
  dispatch({ type: 'appendMessage', sid, message: streamMsg })
  dispatch({ type: 'setTyping', sid, typing: true })
  const run = createStreamRun({
    sid, dispatch, streamRef, queueDelta, closeStream: ctx.closeStream, streamAcc, stopRequestsRef,
    clearPollTimer, pollStateRef, onRunFinished,
  })
  // 收口（finish 到了）⇒ 退订 + 收掉打字态；接管方没有 chat_start 的 promise 兜底。
  const handler = (ev) => {
    run.handle(ev)
    if (!run.state.doneSeen) return
    off()
    reattachOffs.current.delete(sid)
    dispatch({ type: 'setTyping', sid, typing: false })
    // 🔴 接管的那一轮收口 ⇒ 请后端看一眼队列（后端自动续跑就绪 ⇒ 前端对账接管）。
    onRoundIdleImpl(ctx, sid)
  }
  const off = onChatEvent(sid, handler)
  reattachOffs.current.set(sid, off)
  // 让服务端把当前轮的事件补回来（since=0 ⇒ 服务端按轮起点裁剪）。
  wsResumeFrom(sid, handler, (n) => {
    if (n <= 0) {
      // 补发为空 ⇒ 这一轮在接管前就收口了 ⇒ 撤占位、按库里最终稿走。
      // 🔴 但还有一种可能：**后端队列续跑刚起的那一轮还没开始**（本轮收口窗口里查到的
      //    「在跑」其实是上一轮）⇒ 撤完占位稍后再对一次账，别把后端起的那一轮漏掉。
      cleanupTakeover(ctx, sid, off)
      setTimeout(() => { if (ctx.reconcileSession) ctx.reconcileSession(sid) }, 300)
      return
    }
    // 补发非空但**没有 finish** ⇒ 这一轮很可能已在补发窗口外收口：
    // 服务端 roundBase = 上一条 finish 的 seq ⇒ 当前轮的 finish 被结构性排除 ⇒ 接管方永远收不到。
    // ⇒ 查一次真实状态：idle ⇒ 已结束 ⇒ 收口；running ⇒ 继续等（F2 兜底轮询兜底）。
    bridgeChatStatus(sid).then((res) => {
      const st = res?.status || 'idle'
      if (st !== 'running' && st !== 'cancelling') cleanupTakeover(ctx, sid, off)
    }).catch(() => { /* 查不到状态 ⇒ 交给 F2 兜底轮询收口 */ })
  })
  startPollTimer(sid)
  return true
}

    // reply resolve 于 done 事件：本地命令（/help、/exec）直接回内容，
    // 🔴 v1.15.3：+ 本次提问选中的项目 project_id —— 后端按它解析工作目录
    // 🔴 队列消费：queue_ids = 本轮要消费的队列行 id（后端跑起来后删这些行）；
async function requestRoundImpl(ctx, t, sid, images, opts) {
  // 普通消息等 bridgeChatStart 两段式收口。
  // 第 3 参带 Z5 模型下拉的选中值（undefined = 不带，后端回落模型库的全局默认模型）
  // + vision 图片路径数组（空数组也会下发 = 清掉上一轮的图）。
  // （提示词「项目/工作目录：」一行 + 工具 cd 锚点），否则在已有会话里切换项目不会生效。
  //    insert_msg = 队列里「插入」项的文本（本轮并入上下文的信息补充，不落 messagelist）。
  const { currentModelId, focusRef } = ctx
  try {
    return await reply(t, sid, {
      modelId: currentModelId(sid),
      images,
      projectId: focusRef.current?.projectId ?? undefined,
      queueIds: opts.queueIds,
      insertMsg: opts.insertMsg,
    })
  } catch (e) {
    return { sessionId: sid, content: `（错误）${e?.message || String(e)}`, kind: 'error' }
  }
}

function finishRoundImpl(ctx, sid, streamMsg, ans, run) {
  const { closeStream, dispatch, streamAcc } = ctx
  const kind = ans?.kind || 'local'
  if (kind === 'local') {
    // 本地命令（/help、/exec…）没有流式，直接整体落一条消息、丢弃空占位
    closeStream(sid, '')
    dispatch({ type: 'removeMessage', sid, messageId: streamMsg.id })
    dispatch({ type: 'appendMessage', sid, message: assistantMsg(ans.content || '') })
  } else {
    // 流式路径：finish 事件已关流（doneAcc）；否则兜底关流（finish 未到 / 桥出错）
    // 出错时若已有 content 流出 → 保留已流出内容（传 '' 不对账），不拿错误文案覆盖正文
    const fallback = (ans.kind === 'error' && streamAcc(sid)) ? '' : (ans.content || '')
    const finalAcc = run.state.doneSeen ? run.state.doneAcc : closeStream(sid, fallback)
    // 空内容 → 补一条说明，避免气泡凭空消失：
    //   error 时用 uipc error 事件的 errMsg；取消显示「已停止」；其余「无回复内容」
    if (!finalAcc) {
      const fallbackText = ans.content || run.state.doneErrText ||
        (run.state.doneReason === 'cancelled' ? '（已停止）' : '（无回复内容）')
      dispatch({ type: 'removeMessage', sid, messageId: streamMsg.id })
      dispatch({ type: 'appendMessage', sid, message: assistantMsg(fallbackText) })
    }
  }
  dispatch({ type: 'setTyping', sid, typing: false })
}

// —— 跑一轮：用户气泡 → 流式占位 → 事件订阅 → chat_start → 收口 ——
// opts: { queueIds, insertMsg } —— 带上（后端删掉这些行 / 把插入文本并进上下文）。
async function runRoundImpl(ctx, sid, text, images, opts) {
  const { clearPollTimer, closeStream, dispatch, onRunFinished, pollStateRef, queueDelta, refreshQueue, startPollTimer, stateRef, stopRequestsRef, streamAcc, streamRef } = ctx
  const t = (text || '').trim()
  dispatch({ type: 'appendMessage', sid, message: userMsg(images.length ? `${t}\n\n[图片 ×${images.length}]` : t) })
  dispatch({ type: 'setTyping', sid, typing: true })

  // 建流式占位消息（首帧为空，token 到达后由 appendDelta 增量填充）
  // bufRound = 当前缓冲里的增量属于哪一轮（合帧按轮分开，见 lib/streamBuffer.js）。
  const streamMsg = assistantMsg('')
  streamRef.current.set(sid, { messageId: streamMsg.id, buf: '', bufRound: 0, rafId: 0, acc: '' })
  dispatch({ type: 'appendMessage', sid, message: streamMsg })

  // 订阅本 session 的流式事件（词表 = src/uipc/ui_event.h）：
  //   content → rAF 合帧 append；reasoning/tool/log → console；error → 记错误文案；
  //   finish → 关流 + 收口（整轮完成）
  // 🔴 事件处理抽到 app/streamEvents.js：发起方（runRound）与接管方（reattachRun）共用一份，
  //    两处各写一份必然漂移（2026-10-25 续接方案）。
  const run = createStreamRun({
    sid, dispatch, streamRef, queueDelta, closeStream, streamAcc, stopRequestsRef,
    clearPollTimer, pollStateRef, onRunFinished,
  })
  const offEvents = onChatEvent(sid, run.handle)

  startPollTimer(sid)

  const ans = await requestRoundImpl(ctx, t, sid, images, opts)
  offEvents()
  // chat_start 已受理 ⇒ 后端在起 run 后就删掉了本轮消费的队列行 ⇒ 这里立刻刷一次待发队列。
  // 🔴 否则面板要等**整轮跑完**才清空 ⇒ 用户看到「消息已发送，队列里还挂着同一条」。
  await refreshQueue(sid, { silent: true })

  // 若该 session 已被 destroy，则不再 push；这里也要清掉兜底轮询 timer，否则它会
  // 一直每 2s 给一个已经销毁的 sid 发 chat_status（pollStateRef.delete 之后 tick 内
  // `if (!ps) return` 早返不会真发包，但 setInterval 本身仍挂着 —— 泄漏定时器）。
  if (!stateRef.current.sessions[sid]) {
    clearPollTimer(sid)
    pollStateRef.current.delete(sid)
    streamRef.current.delete(sid)
    return
  }

  finishRoundImpl(ctx, sid, streamMsg, ans, run)
  // 本轮收口 ⇒ 请后端看一眼队列（后端在这一刻自动起下一轮）+ 对账（接管后端起的那一轮）。
  await onRoundIdleImpl(ctx, sid)
}

// —— 「停止&插入」：打断当前轮，并让**这一条**下一轮优先跑（不走 FIFO 队首）——
// 队列调度归后端 ⇒ 优先级也提交给后端（priority_id），前端不自己消费队列。
async function stopAndInsertImpl(ctx, sid, item) {
  const { pumpQueue } = ctx
  if (!sid || !item) return
  const res = await pumpQueue(sid, item.id)
  // 🔴 必须看后端回包：选不中这条时后端**静默不起轮**（现场：点了半天没有任何效果）。
  const live = !!ctx.stateRef.current.sessions[sid]?.typing
  const fb = stopInsertFeedback(res, live)
  showToast(fb.text)
  if (fb.kind === 'interrupting') handleStopImpl(ctx, sid)
}

// —— 停止当前 session 的对话 ——
// 按钮文案先「停止中…」，收到 done（finish ok=false）才真正收口（typing=false）。
function handleStopImpl(ctx, sid) {
  const { dispatch, stopRequestsRef } = ctx
  // 重复点击去重
  if (!sid || stopRequestsRef.current.has(sid)) return
  stopRequestsRef.current.set(sid, { requested: true })
  // 🔴 **立刻**给反馈（现场：点了取消半天没反应 ⇒ 用户以为没点上 ⇒ 反复点）。
  //    后端取消是协作式的（要等当前那次模型往返收尾）⇒ 这个「正在中断…」态是过渡态，
  //    收口（setTyping false）时自动清掉。
  if (dispatch) dispatch({ type: 'setStopping', sid, stopping: true })
  // 🔴 **不清**兜底轮询：后端取消是协作式的（chunk 级丢弃，不掐断 SSE 流）⇒ finish 可能很晚才来；
  //    刷新后接管那一轮更是可能永远收不到 finish ⇒ 兜底轮询是唯一能把打字态收掉的路径。
  //    兜底收口走 forceCloseRun(quiet=true) ⇒ 用户点过中断 ⇒ 不弹「通道无响应」错误气泡。
  bridgeChatCancel(sid).catch((e) => {
    // 取消命令本身失败（超时 / 桥不可用）：解除标记，typing 由正常 done 流程收口
    stopRequestsRef.current.delete(sid)
    if (dispatch) dispatch({ type: 'setStopping', sid, stopping: false })
    // eslint-disable-next-line no-console
    console.warn('[chat] chat_cancel 失败:', e?.message)
  })
}

async function handleNewChatImpl(ctx) {
  const { dispatch, flushDraftOf, setPage, setRailRefreshTick, stateRef } = ctx
  // 切走前落库当前会话草稿（与 onOpenSession 同口径）。
  flushDraftOf(stateRef.current.activeSessionId)
  await createSessionAction({
    dispatch,
    get state() { return stateRef.current },
    makeActive: true,
  })
  // Rail 独立 store ⇒ 通知它重拉，左栏才有这条会话行
  setRailRefreshTick((v) => v + 1)
  setPage('chat')
}

// F2 兜底轮询：发起方（runRound）与接管方（reattachRun）共用这一份实现。
function useChatPoll(props) {
  function startPollTimer(sid) {
    return startPollTimerImpl(props, sid)
  }
  return { startPollTimer }
}

// 跑一轮 + 会话空闲后的同步（两者互相调用得到），实现体在模块级函数 ⇒ 每个函数都 <= 50 行。
function useChatRound(ctx) {
  async function runRound(sid, text, images = [], opts = {}) {
    return runRoundImpl(ctx, sid, text, images, opts)
  }
  async function onRoundIdle(sid) {
    return onRoundIdleImpl(ctx, sid)
  }
  return { onRoundIdle, runRound }
}

// 接管一个「还在跑」的会话（页面刷新后打开它时用）。
function useChatAttach(ctx) {
  function reattachRun(sid) {
    return reattachRunImpl(ctx, sid)
  }
  return { reattachRun }
}

// 发送：入队 → 闲时直接发送 / 忙时只入队（后端在收口时消费）。
function useChatSend(ctx, round) {
  async function sendMessage(text, images = [], editId = 0, sidHint = '') {
    return sendMessageImpl(ctx, text, images, editId, sidHint, round.runRound)
  }
  return { sendMessage }
}

// 停止当前轮 / 停止&插入 / 新会话。
function useChatStop(ctx) {
  function handleStop(sid) {
    return handleStopImpl(ctx, sid)
  }
  async function stopAndInsert(sid, item) {
    return stopAndInsertImpl(ctx, sid, item)
  }
  async function handleNewChat() {
    return handleNewChatImpl(ctx)
  }
  return { handleNewChat, handleStop, stopAndInsert }
}

export function useAppChat(props) {
  // 接管订阅的退订函数：sid -> off（接管方没有 chat_start 的 promise 兜底 ⇒ 收口时自己退订）。
  const reattachOffs = useRef(new Map())
  const poll = useChatPoll(props)
  const ctx = { ...props, reattachOffs, startPollTimer: poll.startPollTimer }
  const round = useChatRound(ctx)
  const attach = useChatAttach(ctx)
  const send = useChatSend(ctx, round)
  const stop = useChatStop(ctx)

  return {
    handleNewChat: stop.handleNewChat,
    handleStop: stop.handleStop,
    onRoundIdle: round.onRoundIdle,
    reattachRun: attach.reattachRun,
    sendMessage: send.sendMessage,
    stopAndInsert: stop.stopAndInsert,
  }
}
