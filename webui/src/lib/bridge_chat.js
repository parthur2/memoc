// webui/src/lib/bridge_chat.js —— bridge 的事件层：chat_start/cancel、流式事件订阅（WS 通道 + CEF 桥）。
// 外部一律从 ./lib/bridge 导入（本文件只被 bridge.js 门面与 bridge_http 逻辑引用）。

import { M_F_MODEL_REF, M_F_PROJECT_ID } from './modelcmd'
import { callBridge, registerPending, nextReqId, bridgeChatStatus, bridgeCreateSession } from './bridge_core'
import { onWsEvent, wsChannelMode, wsSubscribe, wsUnsubscribe } from './wsTransport'
import { createIdleGuard } from './chatDoneGuard'

// 已向后端登记过的 sid（本页内存）：登记是幂等的，但每条消息都打一次桥没必要。
const _registeredSessions = new Set()

// 把会话登记进后端运行时（SessionRegistry）—— chat_start 的前置条件。
// 🔴 2026-10-25 回归：删 SSE 事件通道（dccf52b）时把 chat_start 之前那句
// 🔴 **不 await 回包**（只把命令发出去）：桥命令在 CEF UI 线程上**按发送顺序逐条同步处理**
export function ensureRuntimeSession(sessionId) {
  //    bridgeCreateSession(sid) 连带删了（当时只为拿 http_events_port）
  //    ⇒ Rail 建的会话 / 上一轮运行留下的旧会话，chat_start 一律回 "session not found"
  //    ⇒ 界面上表现为「发不出消息」。这里按它真正的职责（登记运行时）加回来。
  //    ⇒ 先发的 create_session 一定先于后发的 chat_start 被处理 ⇒ 后端处理 chat_start 时会话已登记。
  //    若改成 await：① 慢的登记会把整轮推迟（用户看到「点了没反应」）
  //    ② 等回包期间本会话的事件订阅还没挂上 ⇒ 收不到 finish ⇒ 本轮挂到空闲超时才收口。
  // 登记失败不阻断本轮：让 chat_start 自己回明确错误（session not found），比这里抛更可读。
  if (!sessionId || _registeredSessions.has(sessionId)) return false
  _registeredSessions.add(sessionId)
  const onFail = (e) => {
    // 撤掉登记标记 ⇒ 下一条消息会重试登记。
    _registeredSessions.delete(sessionId)
    // eslint-disable-next-line no-console
    console.warn('[bridge] 登记会话到后端失败（chat_start 会回 session not found）:', e?.message || e)
  }
  try {
    bridgeCreateSession(sessionId).then((res) => {
      // 后端回 ok:false 也是登记失败（不是异常）。
      if (res && res.ok === false) onFail(new Error(res.msg || 'create_session 失败'))
    }, onFail)
  } catch (e) {
    onFail(e)
  }
  return true
}

// chat_start：两段式收口。
//   第一段 —— started 确认：C++ 立即回 {ok, started:true}（短超时 5s，回包即视为已受理）。
//   第二段 —— 收口：等事件通道的 uipc {t:'finish', sid, ok, summary, ...}（chat_assemble.cpp
//     在 RPC 回包之后发 finish→idle）。收口幂等（重复 finish 不重复 resolve）。
//     ⚠ 不再等 {t:'done'}：done 是 RPC 回包信封（result 通道）的字段，已不再当事件派发。
//   兜底 —— **空闲**超时 10min（连续 10min 一个事件都没有 ⇒ 才去问后端「你还活着吗」；
//     还在跑就续期，通道断了才失败）。注意是**空闲**不是**总时长** —— 长任务跑超 10min
//     仍在正常推进时不能被判死（用户 2026-10-25 报障，详见 lib/chatDoneGuard.js 抬头）。
// opts: { startedTimeout = 5000, doneTimeout = 600000, maxIdleRenewals = 10 }
// 暴露 settleDone 给外部（如 bridgeChatCancel 失败时主动触发）：
//   取消命令本身失败（5s 超时 / 桥不可用）不能让 bridgeChatStart 的收口等待无限挂死；
//   暴露 settleDone(reject, 'cancel failed') 让 cancel 的 catch 分支立即收口。
const _pendingChat = new Map()   // sessionId -> { reject }
// cancel 路径 reject 时调它立即收口对应 sid 的 bridgeChatStart promise。
// 不能让 bridgeChatCancel fail 的 cancel 路径让 bridgeChatStart 等 done 永远挂死。
function _settleSessionDone(sid, msg) {
  const p = _pendingChat.get(sid)
  if (!p) return false
  _pendingChat.delete(sid)
  p.reject(new Error(msg))
  return true
}
/**
 * chat_start 第 3 参（原空串位）的可选载荷 —— 纯函数，便于单测（见 webui/selftest-settings.mjs）。
 * 🔴 不能把「没选」也编码成 `{"model_id":""}`：那与「显式回到默认」在 C++ 侧不可区分
 *    （见 src/midware/bridge_dispatch.cpp 的 handleChatStart 注释）。
 */
export function chatStartExtra(opts) {
  const o = opts || {}
  const hasModel = o.modelId !== undefined
  const hasImages = Array.isArray(o.images)
  // 🔴 v1.15.3：projectId —— Composer 项目下拉的**当前选中项目**（整数）。
  // undefined / null ⇒ 不带该字段（C++ 侧回落建会话时绑定的项目，行为与从前逐字相同）；
  // 有值 ⇒ 装配期用它解析工作目录（提示词「项目/工作目录：」一行 + 工具 cd 锚点），
  // 这样「在已有会话里把项目切成 videoapp」才会真正生效（否则发出去的工作目录恒为旧值）。
  const hasProject = typeof o.projectId === 'number' && o.projectId > 0
  // 队列消费：本轮要消费的队列行 id（数组才带；空数组 = 显式「本轮不消费队列」）。
  const hasQueueIds = Array.isArray(o.queueIds)
  // 队列里的插入项文本（非空才带；空串 = 本轮无插入 ⇒ 不带字段，老调用方逐字不变）。
  const hasInsertMsg = typeof o.insertMsg === 'string' && o.insertMsg !== ''
  if (!hasModel && !hasImages && !hasProject && !hasQueueIds && !hasInsertMsg) return ''
  const payload = {}
  // 🔴 模型用 **model_ref**（= models.mid，模型行主键整数）—— 不是 model_id 字符串。
  if (hasModel) payload[M_F_MODEL_REF] = o.modelId
  if (hasImages) payload.images = o.images
  if (hasProject) payload[M_F_PROJECT_ID] = o.projectId
  if (hasQueueIds) payload.queue_ids = o.queueIds
  if (hasInsertMsg) payload.insert_msg = o.insertMsg
  return JSON.stringify(payload)
}

function createChatWaiter() {
  const w = {
    settled: false,
    off: () => {},
    statusTimer: 0,
    sawRunning: false,
    idleStreak: 0,
    idleGuard: null,
    doneResolve: null,
    doneReject: null,
    doneP: null,
  }
  w.doneP = new Promise((res, rej) => { w.doneResolve = res; w.doneReject = rej })
  w.settleDone = (fn, val) => {
    // 幂等：重复 finish 不重复收口
    if (w.settled) return false
    w.settled = true
    try { w.off() } catch (_) { /* ignore */ }
    if (w.idleGuard) w.idleGuard.stop()
    if (w.statusTimer) { clearInterval(w.statusTimer); w.statusTimer = 0 }
    fn(val)
    return true
  }
  return w
}

function subscribeChatDone(w, sessionId, doneTimeout, opts) {
  w.off = onChatEvent(sessionId, (ev) => {
    // 🔴 收到**任何**事件都重置空闲计时（长任务持续推进 ⇒ 不该被判死）。
    if (w.idleGuard) w.idleGuard.arm()
    // uipc finish = 整轮收口（chat_assemble.cpp 发）。finish 无 reqId（会话级）；
    // busy 语义下同 session 只有一个在飞请求，故直接收口，不再做 reqId/reason 相关性判定。
    if (ev.t !== 'finish') return
    if (w.settleDone(w.doneResolve, ev)) {
      _pendingChat.delete(sessionId)
    }
  })
  w.idleGuard = createIdleGuard({
    timeoutMs: doneTimeout,
    maxRenewals: opts.maxIdleRenewals == null ? 10 : opts.maxIdleRenewals,
    checkStatus: () => bridgeChatStatus(sessionId),
    onFail: (status) => {
      const msg = status === 'idle'
        ? '事件通道中断：本轮已结束但未收到完成事件'
        : `chat_start 超时：${doneTimeout / 1000}s 内未收到 finish 事件`
      if (w.settleDone(w.doneReject, new Error(msg))) _pendingChat.delete(sessionId)
    },
  })
  w.idleGuard.arm()
}

//   返回 true = 已提前收口（done 先到 / 启动失败），调用方直接交出 done 等待器；
//   返回 false = 启动正常，继续等 finish 事件。
async function awaitChatStarted(w, sessionId, reqId, startedTimeout) {
  let started
  try {
    started = await new Promise((resolve, reject) => {
      registerPending(sessionId, reqId, resolve, reject, startedTimeout,
        `chat_start 启动确认超时（${startedTimeout / 1000}s 内未收到回包）`)
    })
  } catch (e) {
    // done 已先到（done 即首包）→ 以 done 为准
    if (w.settled) return true
    // 启动失败：收掉 done 等待，防 handler / timer 泄漏
    w.settled = true
    try { w.off() } catch (_) { /* ignore */ }
    if (w.idleGuard) w.idleGuard.stop()
    _pendingChat.delete(sessionId)
    throw e
  }
  if (w.settled) return true
  if (started && started.ok === false) {
    // C++ 拒绝启动（session busy / session not found 等）—— 永远不会有 done，立即失败
    w.settled = true
    try { w.off() } catch (_) { /* ignore */ }
    if (w.idleGuard) w.idleGuard.stop()
    _pendingChat.delete(sessionId)
    throw new Error(started.msg || 'chat_start 被 C++ 拒绝')
  }
    // 🔴 busy 预检命中（2026-10-24 修）：C++ 回 {ok:true, started:true, busy:true} —— **不会起新 run**，
    //   因此永远不会有 finish 事件。之前只判 ok===false ⇒ busy 被当成「已受理」⇒ 空等 doneTimeout
    //   （600s）才报「chat_start 超时：600s 内未收到 finish 事件」。这里必须立即失败。
  if (started && started.busy === true) {
    w.settled = true
    try { w.off() } catch (_) { /* ignore */ }
    if (w.idleGuard) w.idleGuard.stop()
    _pendingChat.delete(sessionId)
    throw new Error(started.msg || '该会话正在运行中，请等当前轮结束后再发')
  }
  return false
}

  // —— 后端状态兜底轮询（断链检测，2026-10-24 修）——
  //   chat_status 走 RPC 回包通道（window.onCppResult），**不受事件通道被掐断影响**
  // 🔴 连续两次 idle 才判「通道断了」：单次 idle 可能是「后端已收口、finish 事件还在路上」的竞态。
function startStatusPoll(w, sessionId) {
  //   ⇒ 它是「后端到底还跑不跑」的权威信号。
  //   判定只看一种情形：**见过 running 之后变 idle** —— 本轮已结束但没收到 finish
  //   ⇒ 事件通道被掐断（旧实现里是「另一个会话抢走了进程级发射器」）⇒ 立即失败。
  //   「通道从头就没活」由 App 侧 F2 兜底轮询负责（见 useAppChat.js），两者互斥、不会重复报错。
  const STATUS_POLL_MS = 2000
  w.statusTimer = setInterval(() => {
    bridgeChatStatus(sessionId).then((res) => {
      const status = res && res.status
      if (status === 'running' || status === 'cancelling') { w.sawRunning = true; w.idleStreak = 0; return }
      if (status !== 'idle' || !w.sawRunning) { w.idleStreak = 0; return }
      w.idleStreak += 1
      if (w.idleStreak < 2) return
      if (w.settleDone(w.doneReject, new Error('事件通道中断：本轮已结束但未收到完成事件'))) {
        _pendingChat.delete(sessionId)
      }
    }).catch(() => { /* 状态查询失败一律静默 —— 不打断正常对话 */ })
  }, STATUS_POLL_MS)
}

export function bridgeChatStart(content, sessionId, opts = {}) {
  const startedTimeout = opts.startedTimeout ?? 5000
  const doneTimeout = opts.doneTimeout ?? 10 * 60 * 1000
  const reqId = nextReqId()
  // 第 3 参承载对话页模型下拉的选中值。字段名取自 modelcmd.js 的唯一词表
  // （与 src/uipc/model_cmd.h 逐字对齐）。
  const extra = chatStartExtra(opts)
  return (async () => {
    // 前置：后端运行时必须先认识这个 sid，否则 chat_start 回 "session not found"。
    //   🔴 不 await 回包（见 ensureRuntimeSession 的注释）：桥命令按发送顺序处理 ⇒ 登记必在 chat_start 之前生效。
    ensureRuntimeSession(sessionId)
    if (!callBridge('chat_start', content, extra, String(reqId), sessionId)) {
      throw new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）')
    }

    // —— 第二段的收口等待器：先于回包订阅，防 finish 抢在 started 回包之前到达 ——
    const w = createChatWaiter()
    // 暴露给外部 cancel 路径：cancel 失败 reject 时由它按 sid 找 pending 收口。
    _pendingChat.set(sessionId, { reject: w.doneReject })
    subscribeChatDone(w, sessionId, doneTimeout, opts)
    if (await awaitChatStarted(w, sessionId, reqId, startedTimeout)) return w.doneP
    startStatusPoll(w, sessionId)
    return w.doneP
  })()
}

// H-2 修复：chat_cancel 失败 → 主动 settleDone 收口对应 sid 的 bridgeChatStart promise。
// （done 不来、doneTimeout 默认 10 分钟），UI 卡在 typing 状态。
// 暴露函数：cancel 路径调用 _settleChatByCancel(sid, reason) 立即 reject done promise。
export function _settleChatByCancel(sid, reason = 'cancel failed') {
  // 否则 bridgeChatCancel fail 的 cancel 路径下，bridgeChatStart 等 done 的 promise 永远挂死
  return _settleSessionDone(sid, reason)
}

// chat_cancel：请求 C++ 取消当前 session 的对话。
// reject 时主动调 _settleChatByCancel(sid, 'cancel failed') 收口 bridgeChatStart
// 等 done 的 promise。否则 cancel 失败让 UI 永远卡 typing 状态。
export function bridgeChatCancel(sessionId, timeout = 5000) {
  // 协议与其它桥命令同构：cmd='chat_cancel'，c=reqId，第 5 参 sessionId。
  // C++ 端回 {ok, msg:'cancelling'}（本 Promise 收口），随后另推 done{reason:'cancelled'}
  // 事件收掉 chat_start 的等待 —— 因此这里不等 done，只确认命令已受理。
  // 返回 Promise<{ ok, msg?, sessionId, reqId, ... }>；桥不可用时 reject。
  const reqId = nextReqId()
  return new Promise((resolve, reject) => {
    if (!callBridge('chat_cancel', '', '', String(reqId), sessionId)) {
      _settleSessionDone(sessionId, 'cppBridge 不可用，cancel 失败')
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    // registerPending 内 setTimeout 触发 reject 时也要 settle bridgeChatStart
    const wrappedReject = (err) => {
      _settleSessionDone(sessionId, 'chat_cancel 超时 / 失败: ' + (err?.message || String(err)))
      reject(err)
    }
    registerPending(sessionId, reqId, resolve, wrappedReject, timeout, 'chat_cancel 超时')
  })
}

// —— 流式事件通道（词表见 src/uipc/ui_event.h）——
// C++ 侧载荷由 agent::uipc::encode* 生成（与 TUI 子进程 stdout 同源），经 window.onCppEvent
// 投递，统一按 ev.sid 路由。本通道出现的事件：
//   content   —— text: 正文增量（r=轮次, i=分片序号）
//   reasoning —— text: 思考增量
//   tool      —— 工具调用结束（a/desc/target/ok/out/ms/dl/db/al/rm/p）
//   log       —— 日志文本
//   round/req/idle/paths/error —— 轮次/请求/待命/路径/错误（按需消费）
//   finish    —— 整轮收口（ok/summary/resultsummary/exit）；bridgeChatStart 以此收口
// ⚠ RPC 回包信封（result 通道，见 window.onCppResult）不属于本词表：它的 sessionId/reqId 只做
//   寻址与 pending Promise 的关联，不再被当成事件派发。
const eventHandlers = new Map()   // sid -> Set<fn>
// 进程级订阅者：收**全部**事件（含不带 sid 的 schema）。attention（提示）与 schema（协议版本）
// 需要「不管用户在看哪个会话都要收到」——schema 甚至不带 sid，per-sid 表根本路由不到它。
const globalHandlers = new Set()

// 订阅某个 session 的聊天事件；返回 off 函数。
// 多订阅者：bridgeChatStart 的 finish 收口与 App 的流式渲染会同时挂同一个 sid，用 Set 共存。
// 🔴 有人订阅某个 sid ⇒ WS 通道也要订阅它（否则事件到不了前端）；最后一个订阅者退订时才取消。
export function onChatEvent(sid, fn) {
  let set = eventHandlers.get(sid)
  if (!set) { set = new Set(); eventHandlers.set(sid, set) }
  set.add(fn)
  wsSubscribe(sid)
  return () => {
    const s = eventHandlers.get(sid)
    if (!s) return
    s.delete(fn)
    if (s.size === 0) {
      eventHandlers.delete(sid)
      wsUnsubscribe(sid)
    }
  }
}

// 订阅**全部**事件（进程级）；返回 off 函数。
// 用途：attention（跨会话提示）/ schema（进程级协议版本，不带 sid）。App 挂一次即可。
export function onAnyChatEvent(fn) {
  globalHandlers.add(fn)
  return () => globalHandlers.delete(fn)
}

function _dispatchEvent(ev) {
  // 先喂进程级订阅者（含无 sid 的 schema）；再按 sid 路由到会话订阅者。
  if (ev && typeof ev === 'object' && ev.t) {
    for (const fn of [...globalHandlers]) {
      try { fn(ev) } catch (_) { /* 单个订阅者异常不影响其它 */ }
    }
  }
  // 路由键 = uipc 事件词表的 sid（见 src/uipc/ui_event.h）。事件通道的会话字段是 sid；
  // RPC 回包信封的会话字段才是 sessionId（那条路走 onCppResult，不经本函数）。
  // 统一改名后不再回退读 ev.sessionId：所有事件生产者（planner_sink.cpp /
  // chat_assemble.cpp）都改发 sid，且 JS 与 C++ 一起构建发布，没有跨构建的在飞事件帧。
  const sid = ev && ev.sid
  if (!sid) return
  const set = eventHandlers.get(sid)
  if (!set) return
  for (const fn of [...set]) {
    try { fn(ev) } catch (_) { /* 单个订阅者异常不影响其它 */ }
  }
}

// WS 通道：事件与 CEF 桥**同进 _dispatchEvent** ⇒ 订阅者代码一行不用改。
onWsEvent((ev) => _dispatchEvent(ev))

// 🔴 node 侧（自检脚本 esbuild 打包后跑）没有 window ⇒ 只在浏览器环境装事件通道。
if (typeof window !== 'undefined') {
  window.onCppEvent = (ev) => {
    // 通道已切到 WS ⇒ 这条事件会由 WS 通道送达（带 seq、可续传）⇒ 这里丢弃，避免重复渲染。
    if (wsChannelMode() === 'ws') return
    _dispatchEvent(ev)
  }
}
