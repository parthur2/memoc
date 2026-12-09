// wsTransport.js —— WS 事件通道（前端侧）：连接 / 退避重连 / 订阅 / 续传 / 心跳判死 / 幂等去重。
//   🔴 补发（resume）只回「当前轮」的事件（服务端按轮起点裁剪）⇒ 接管方拿到的是本轮正文，
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { callGlobalBridge } from './bridge_core'

const RECONNECT_BASE_MS = 1000
const RECONNECT_MAX_MS = 10000
// 心跳判死：服务端每 15s 推一条 {t:'ping'}；45s 没有任何消息 ⇒ 连接已死 ⇒ 强制重连。
const WATCHDOG_MS = 45000
// 补发自激防护：同一 sid 至多一个在途补发；失败重试按指数退避（100→200→400→800→1600ms）。
const RESUME_BACKOFF_MS = [100, 200, 400, 800, 1600]
// 重试上限（不含首发）：超过 ⇒ 放弃补发、转 DB 对账，前端不再追问。
const RESUME_MAX_RETRIES = 5
// 静默超过这个时长 ⇒ 上一轮补发事件已结束 ⇒ 重试计数清零（否则一次故障后永久放弃补发）。
const RESUME_IDLE_RESET_MS = 30000

let sock = null
let port = 0
let token = ''            // 握手令牌（进程级能力凭证；没有它服务端一律 401）
let backoffMs = RECONNECT_BASE_MS
let reconnectTimer = null
let watchdogTimer = null
let lastSeenAt = 0
let stopping = false
// 页面正在离开（刷新 / 关闭）⇒ 不再退避重连（服务端会立刻释放这条连接）。
let leaving = false
// 通道切换同步屏障：已发 ping、等服务端 pong（证明 sub 已被处理）。
let switchPending = false
let switchFallbackTimer = null
// 前端侧的通道标记：'cef' = 老桥（默认，保证 WS 起不来时应用照常能用）。
let channelMode = 'cef'

const subs = new Set()        // 已向服务端订阅的 sid
const lastSeq = new Map()     // sid → 已收到的最大 seq（续传游标）
const baselined = new Set()   // sid → 已建立基线（第一个到达的事件即基线）
const streams = new Map()     // sid → {last, round}（服务端 hello 帧给的流快照）
const replay = new Map()      // sid → 接管回调（补发模式：这批帧只交给它）
// sid → 补发状态机：{attempts, pending, timer, lastReqAt, exhausted}。
const resumeStates = new Map()
const eventHandlers = new Set()
const gapHandlers = new Set()
const helloHandlers = new Set()
const sessionStatusHandlers = new Set()

function log(...args) {
  if (typeof console !== 'undefined' && console.warn) console.warn('[ws]', ...args)
}

// 事件回调注册（返回 off 函数）。
export function onWsEvent(fn) {
  eventHandlers.add(fn)
  return () => eventHandlers.delete(fn)
}

// 缺口回调：服务端说事件永久丢失 ⇒ 上层转 DB 对账。
export function onWsGap(fn) {
  gapHandlers.add(fn)
  return () => gapHandlers.delete(fn)
}

// hello 回调：服务端告知「哪些 sid 还有活跃流、各自停在哪」。
// 🔴 注册时**立即回放**最近一次 hello ⇒ 订阅者晚于握手到达也不会漏（竞态窗口）。
export function onWsHello(fn) {
  helloHandlers.add(fn)
  if (streams.size) {
    try { fn(snapshotStreams()) } catch (_) { /* 单个订阅者异常不影响其它 */ }
  }
  return () => helloHandlers.delete(fn)
}

// 当前通道模式（'ws' | 'cef'）—— 供 CEF 侧决定要不要丢弃事件。
export function wsChannelMode() {
  return channelMode
}

// 会话状态回调（进程级广播：哪些会话正在对话）。返回 off 函数。
export function onSessionStatus(fn) {
  sessionStatusHandlers.add(fn)
  return () => sessionStatusHandlers.delete(fn)
}

// 服务端 hello 帧的流快照（sid → {last, round}）。
export function wsStreams() {
  return snapshotStreams()
}

function snapshotStreams() {
  const out = {}
  for (const [sid, info] of streams) out[sid] = { ...info }
  return out
}

function send(obj) {
  if (!sock || sock.readyState !== 1) return false
  try {
    sock.send(JSON.stringify(obj))
    return true
  } catch (e) {
    log('send failed', e)
    return false
  }
}

// 补发状态（按 sid）：attempts=已发次数，pending=在途（已发未回 resumed），timer=重试定时器。
function resumeStateOf(sid) {
  let st = resumeStates.get(sid)
  if (!st) {
    st = { attempts: 0, pending: false, timer: null, lastReqAt: 0, exhausted: false }
    resumeStates.set(sid, st)
  }
  return st
}

// 清掉某 sid 的补发状态（接管 / 退订时用）：连重试计数一起清。
function clearResumeState(sid) {
  const st = resumeStates.get(sid)
  if (st && st.timer) clearTimeout(st.timer)
  resumeStates.delete(sid)
}

// 只清「在途 + 定时器」，保留重试计数（缺口没覆盖当前位置时用 ⇒ 退避不失效）。
function abortResumePending(sid) {
  const st = resumeStates.get(sid)
  if (!st) return
  if (st.timer) { clearTimeout(st.timer); st.timer = null }
  st.pending = false
}

// 重置补发轮次：这段缺口已由 gap 帧说清（补不回来）⇒ 不再追同一段。
function resetResumeEpisode(sid) {
  const st = resumeStates.get(sid)
  if (!st) return
  if (st.timer) { clearTimeout(st.timer); st.timer = null }
  st.attempts = 0
  st.exhausted = false
  st.lastReqAt = 0
  st.pending = false
}

// 发一条补发请求（since = 当前游标）。连不上就不算发出（重连时会按游标续传）。
function sendResume(sid, st) {
  const ok = send({ t: 'resume', sid, since: lastSeq.get(sid) ?? 0 })
  st.pending = ok
  if (!ok) log('resume 发出失败（连接未就绪）', sid)
}

// 放弃补发：重试到上限 ⇒ 转 DB 对账（上层按缺口范围回库补齐），前端不再追问。
function exhaustResume(sid, st) {
  abortResumePending(sid)
  st.exhausted = true
  st.attempts = RESUME_MAX_RETRIES + 1
  const cur = lastSeq.get(sid) ?? 0
  log('补发重试达上限，转 DB 对账', sid, 'seq=' + cur)
  notifyGapHandlers({ sid, from: cur + 1, to: cur })
}

// 请求补发：同一 sid 至多一个在途；失败重试指数退避；超上限放弃（转 DB 对账）。
function requestResume(sid) {
  const st = resumeStateOf(sid)
  if (st.pending || st.timer) return false
  const now = Date.now()
  if (now - st.lastReqAt > RESUME_IDLE_RESET_MS) { st.attempts = 0; st.exhausted = false }
  if (st.exhausted) return false
  if (st.attempts > RESUME_MAX_RETRIES) { exhaustResume(sid, st); return false }
  const delay = st.attempts === 0 ? 0 : RESUME_BACKOFF_MS[Math.min(st.attempts - 1, RESUME_BACKOFF_MS.length - 1)]
  st.attempts += 1
  st.lastReqAt = now
  if (delay <= 0) { sendResume(sid, st); return true }
  st.timer = setTimeout(() => { st.timer = null; sendResume(sid, st) }, delay)
  return true
}

// 通知上层：某段事件永久丢失 ⇒ 转 DB 对账。
function notifyGapHandlers(info) {
  for (const fn of [...gapHandlers]) {
    try { fn(info) } catch (_) { /* ignore */ }
  }
}

// 订阅一个 sid：连接已建立 ⇒ 立刻发 sub；未建立 ⇒ 记进 subs，等连上时一起发。
// 🔴 判据是「连接有没有开」，**不是** channelMode（那是"事件出口切到 WS 了没"）：
//    启动期 sid 订阅往往发生在 socket 已连上、但 set_event_channel 回包还没到的那一瞬；
export function wsSubscribe(sid) {
  //    用 channelMode 判 ⇒ sub 被跳过 ⇒ 服务端没订阅 ⇒ 该 sid 的事件全丢（真机闸门实测）。
  if (!sid || subs.has(sid)) return
  subs.add(sid)
  if (!sock || sock.readyState !== 1) return
  const base = lastSeq.get(sid)
  if (base == null) send({ t: 'sub', sid })
  else send({ t: 'resume', sid, since: base })
}

// 接管一个会话的流（页面刷新后打开一个「还在跑」的会话时用）。
// 🔴 为什么要按 seq 排序：请求补发之前已经进队的实时帧会**先**于补发帧到达，
// 🔴 游标在此**清零** ⇒ 补发来的帧按新事件处理（不被幂等检查当重复丢掉）。
export function wsResumeFrom(sid, handler, onDone) {
  //   · 服务端把**当前轮**的事件补发回来（since=0 ⇒ 由服务端按轮起点裁剪）；
  //   · 补发期间到达的帧先按 seq 存着，等补发结束（resumed）按 seq 升序交给接管方；
  //   · 补发结束后回到正常派发，后续实时帧照常进占位消息。
  //   · onDone(补发帧数)：补发结束回调。补发为空 ⇒ 那一轮在接管前就收口了（收口事件落在
  //     补发窗口之后）⇒ 接管方据此撤掉占位、按库里最终稿走。
  //    直接照收 ⇒ 占位消息里的正文顺序会乱（先尾后头）。
  // 🔴 socket 还没就绪 ⇒ 返回 false 且**不丢请求**：replay 状态留着，
  //    连接一就绪（onOpen）就补发 resume since=0（否则接管请求永远丢失 ⇒ 接管方拿不到那段正文）。
  if (!sid) return false
  replay.set(sid, { handler: handler || null, onDone: onDone || null, frames: new Map() })
  lastSeq.delete(sid)
  baselined.delete(sid)
  clearResumeState(sid)
  subs.add(sid)
  if (!sock || sock.readyState !== 1) return false
  send({ t: 'resume', sid, since: 0 })
  return true
}

// 取消订阅。
// 🔴 lastSeq / baselined **不清**：留着游标 ⇒ 将来再订阅同一 sid 时发 resume(since=游标)
//    ⇒ 服务端把中间漏掉的事件补发回来；清掉就会静默丢事件。
export function wsUnsubscribe(sid) {
  if (!sid) return
  subs.delete(sid)
  replay.delete(sid)
  clearResumeState(sid)
  send({ t: 'unsub', sid })
}

// seq 连续性判定：返回 'ok' | 'dup' | 'gap'。
function seqState(sid, seq) {
  // 第一个事件即基线（不比较）
  if (!baselined.has(sid)) return 'ok'
  const prev = lastSeq.get(sid) ?? 0
  if (seq <= prev) return 'dup'
  if (seq !== prev + 1) return 'gap'
  return 'ok'
}

// 派发一条事件：补发模式 ⇒ 存起来等补发结束按 seq 升序交付；正常 ⇒ 给全部订阅者。
function dispatchEvent(sid, ev, seq) {
  const rp = replay.get(sid)
  if (rp) {
    rp.frames.set(seq, ev)
    return
  }
  for (const fn of [...eventHandlers]) {
    try { fn(ev, sid) } catch (_) { /* 单个订阅者异常不影响其它 */ }
  }
}

// 补发结束：把攒下的帧按 seq 升序交给接管方（seq 是 per-sid 单调 ⇒ 升序 = 事件先后顺序）。
function flushReplay(sid) {
  const rp = replay.get(sid)
  if (!rp) return
  replay.delete(sid)
  const seqs = [...rp.frames.keys()].sort((a, b) => a - b)
  for (const s of seqs) {
    try { if (rp.handler) rp.handler(rp.frames.get(s), sid) } catch (_) { /* ignore */ }
  }
  if (rp.onDone) {
    try { rp.onDone(seqs.length) } catch (_) { /* ignore */ }
  }
}

// 事件帧：seq 连续 ⇒ 派发；重复 ⇒ 丢弃；缺口 ⇒ 请服务端补发（乱序的那条不派发）。
function handleEventFrame(msg) {
  const sid = msg.sid
  const seq = Number(msg.seq) || 0
  const ev = msg.ev
  if (!sid || !ev) return
  const st = seqState(sid, seq)
  if (st === 'dup') return
  if (st === 'gap') {
    // 不派发乱序事件：请服务端从 lastSeq 补发，补齐后才继续（互斥 + 退避 ⇒ 绝不并发追问）。
    requestResume(sid)
    return
  }
  baselined.add(sid)
  lastSeq.set(sid, seq)
  dispatchEvent(sid, ev, seq)
  return
}

// gap 帧：seq <= to 的事件已永久丢失 ⇒ 游标抬到 to（只前进不后退）+ 通知上层转 DB 对账。
function handleGapFrame(msg) {
  const sid = msg.sid
  if (sid) {
    const cur = lastSeq.get(sid) ?? 0
    const from = Number(msg.from) || 0
    const to = Number(msg.to) || 0
    const covers = to > cur && from <= cur + 1
    if (covers) {
      // 缺口正好压在我下一条上 ⇒ 那段永久没了 ⇒ 游标直接抬到 to，后续补发帧才接得上。
      lastSeq.set(sid, to)
      baselined.add(sid)
      resetResumeEpisode(sid)
    } else {
      // 与当前位置无关的远端缺口 ⇒ 不动游标，但别让重试计数被反复清零（否则退避失效又成紧循环）。
      abortResumePending(sid)
    }
  }
  notifyGapHandlers({ sid, from: msg.from, to: msg.to })
  return
}

// hello 帧：登记各 sid 的流快照 + 自动订阅活跃 sid + 通知 hello 订阅者。
function handleHelloFrame(msg) {
  const map = msg.streams || {}
  for (const sid of Object.keys(map)) {
    const info = map[sid] || {}
    streams.set(sid, {
      last: Number(info.last) || 0,
      round: Number(info.round) || 0,
    })
    // 自动订阅服务端还有活跃流的 sid ⇒ 后台正在跑的会话，事件不落地也能收到
    //   （运行态面板 / 侧栏标题随事件实时更新）。
    // 🔴 顶替：服务端收到同 sid 的订阅会把旧连接摘掉 ⇒ F5 刷新后不会两条连接并存。
    if (!subs.has(sid)) wsSubscribe(sid)
  }
  const snap = snapshotStreams()
  for (const fn of [...helloHandlers]) {
    try { fn(snap) } catch (_) { /* ignore */ }
  }
  return
}

// 一次补发开始 ⇒ 游标对齐到补发起点（**只前进不后退**）⇒ 补发来的帧按新事件处理。
//   🔴 不能后退：请求补发期间客户端可能已经收到更晚的实时帧（游标被推到最新），
//      此时若被 resuming 拉回旧位置，补发来的整段帧都会被幂等检查当重复丢掉 ⇒ 永远追不上。
function handleResumingFrame(msg) {
  const sid = msg.sid
  const from = Number(msg.from) || 0
  if (sid) {
    if (from > 0) {
      const cur = lastSeq.get(sid) ?? 0
      lastSeq.set(sid, Math.max(from, cur))
      baselined.add(sid)
    } else { lastSeq.delete(sid); baselined.delete(sid) }
  }
  return
}

// 一次补发结束 ⇒ 在途标记清掉（允许下一次补发）+ 把攒下的帧按 seq 升序交给接管方。
function handleResumedFrame(msg) {
  const sid = msg.sid
  if (sid) {
    const st = resumeStates.get(sid)
    if (st) st.pending = false
    flushReplay(sid)
  }
  return
}

// session_status 帧：一次性给出「正在对话」的会话清单（不在清单里 = 不在对话中 ⇒ 前端自愈）。
function handleSessionStatusFrame(msg) {
  const list = Array.isArray(msg.sessions) ? msg.sessions : []
  const running = list
    .filter((it) => it && it.sid && Number(it.st) === 1)
    .map((it) => String(it.sid))
  for (const fn of [...sessionStatusHandlers]) {
    try { fn(running) } catch (_) { /* ignore */ }
  }
}

// ping 帧：回一个 pong（服务端按此判活）。
function handlePingFrame() {
  send({ t: 'pong' })
  return
}

// 服务端对我们的 ping 的回包 ⇒ 它已按序处理完此前的 sub ⇒ 可以切通道了。
function handlePongFrame(msg) {
  if (switchPending) {
    switchPending = false
    if (switchFallbackTimer) { clearTimeout(switchFallbackTimer); switchFallbackTimer = null }
    switchToWs()
  }
  return
}

// 服务端 → 客户端信封分发。
function handleEnvelope(msg) {
  if (!msg || typeof msg !== 'object') return
  const t = msg.t
  if (t === 'ev') return handleEventFrame(msg)
  if (t === 'gap') return handleGapFrame(msg)
  if (t === 'hello') return handleHelloFrame(msg)
  if (t === 'resuming') return handleResumingFrame(msg)
  if (t === 'resumed') return handleResumedFrame(msg)
  if (t === 'session_status') return handleSessionStatusFrame(msg)
  if (t === 'ping') return handlePingFrame()
  if (t === 'pong') return handlePongFrame(msg)
}

// 切到 WS 通道：让 C++ 侧把事件出口从 CEF 桥切到 WS（切换立即生效）。
function switchToWs() {
  callGlobalBridge('set_event_channel', { mode: 'ws' }, 3000)
    .then(() => { channelMode = 'ws' })
    .catch((e) => log('set_event_channel ws failed', e))
}

// 连接建立：把已知的 sid 全部补上（重连时用 resume 续传，首次用 sub）。
function onOpen() {
  backoffMs = RECONNECT_BASE_MS
  lastSeenAt = Date.now()
  for (const sid of subs) {
    // 接管模式（replay）优先：必须发 resume since=0 让服务端把**当前轮**补回来。
    //   发 sub 只是订阅 ⇒ 拿不到补发内容 ⇒ 接管方永远等不到那段正文。
    //   🔴 这条也覆盖「接管请求发在 socket 还没就绪时」的情形：那时请求被丢弃，
    //      但 replay 状态留着 ⇒ 连接一开就补发（否则接管请求永远丢失）。
    if (replay.has(sid)) { send({ t: 'resume', sid, since: 0 }); continue }
    const base = lastSeq.get(sid)
    if (base == null) send({ t: 'sub', sid })
    else send({ t: 'resume', sid, since: base })
  }
  // 同步屏障：同一连接上的帧**有序**处理 ⇒ 收到服务端 pong 即证明上面的 sub 已被处理
  // ⇒ 此后再让 C++ 侧切事件出口，不会出现「事件已切到 WS、但前端还没订阅」的空洞。
  switchPending = true
  send({ t: 'ping' })
  // 兜底：万一 pong 丢了，3 秒后照样切（留在 CEF 桥也能用，只是没走 WS）。
  switchFallbackTimer = setTimeout(() => {
    if (switchPending) {
      switchPending = false
      switchToWs()
    }
  }, 3000)
}

// 连接断开：退避重连（1s→2s→4s…封顶 10s）。
function onClose() {
  sock = null
  if (stopping || leaving) return
  switchPending = false
  if (switchFallbackTimer) { clearTimeout(switchFallbackTimer); switchFallbackTimer = null }
  if (channelMode === 'ws') {
    // WS 断了 ⇒ 退回 CEF 桥，别让界面彻底哑掉（重连成功会自动切回 ws）。
    channelMode = 'cef'
    callGlobalBridge('set_event_channel', { mode: 'cef' }, 3000).catch(() => { /* ignore */ })
  }
  const delay = backoffMs
  backoffMs = Math.min(backoffMs * 2, RECONNECT_MAX_MS)
  reconnectTimer = setTimeout(openSocket, delay)
}

function openSocket() {
  if (stopping || leaving || !port) return
  if (sock && (sock.readyState === 0 || sock.readyState === 1)) return
  try {
    // token 是进程级能力凭证（服务端 401 校验）⇒ 必须带上。
    const url = `ws://127.0.0.1:${port}/ws?token=${encodeURIComponent(token)}`
    const s = new WebSocket(url)
    sock = s
    s.onopen = () => onOpen()
    s.onmessage = (e) => {
      lastSeenAt = Date.now()
      try { handleEnvelope(JSON.parse(e.data)) } catch (err) { log('bad frame', err) }
    }
    s.onclose = () => onClose()
    s.onerror = () => { /* onclose 紧随其后，统一在那里处理重连 */ }
  } catch (e) {
    log('open failed', e)
    onClose()
  }
}

// 心跳看门狗：太久没消息 ⇒ 判定连接已死 ⇒ 强制 close 让 onClose 走重连。
function startWatchdog() {
  if (watchdogTimer) clearInterval(watchdogTimer)
  watchdogTimer = setInterval(() => {
    if (!sock || sock.readyState !== 1) return
    if (!lastSeenAt) return
    if (Date.now() - lastSeenAt > WATCHDOG_MS) {
      log('watchdog: 连接无响应，强制重连')
      try { sock.close() } catch (_) { /* ignore */ }
    }
  }, 5000)
}

// 页面离开（刷新 / 关闭 / 切走）⇒ 立刻断开。
//   🔴 不关的话：浏览器发 FIN 有延迟，半开连接更是永远不断 ⇒ 服务端白占 2 个线程 + socket，
//      每次刷新漏一条（用户 2026-10-25 报障「刷新后旧连接无限占用」）。
function onPageHide() {
  leaving = true
  try { if (sock) sock.close() } catch (_) { /* ignore */ }
  sock = null
}

// bfcache 恢复（页面被缓存后又被切回来）⇒ 重连。
//   🔴 普通刷新不走这条（页面整体重建 ⇒ 新连接由新页面建立）。
function onPageShow(e) {
  if (!e || e.persisted !== true) return
  leaving = false
  stopping = false
  openSocket()
}

if (typeof window !== 'undefined' && window.addEventListener) {
  window.addEventListener('pagehide', onPageHide)
  window.addEventListener('pageshow', onPageShow)
}

// 启动：问后端要端口（event_server_info），能连就连；连不上就留在 CEF 桥。
export async function startWsTransport() {
  stopping = false
  leaving = false
  if (!port) {
    // 首次启动：问后端要端口（event_server_info）。
    try {
      const res = await callGlobalBridge('event_server_info', {}, 3000)
      if (!res || res.ok === false) { log('event_server_info 不可用', res); return }
      if (!res.ws_enabled || !res.port) { log('后端未启用 WS 事件通道'); return }
      port = Number(res.port)
      if (!port) return
      token = String(res.ws_token || '')
      if (!token) { log('后端未下发握手令牌，WS 不可用'); return }
    } catch (e) {
      log('startWsTransport 失败（留在 CEF 桥通道）', e)
      return
    }
  }
  openSocket()
  startWatchdog()
}

// 停止（应用卸载 / 切通道时）。
export function stopWsTransport() {
  stopping = true
  if (reconnectTimer) clearTimeout(reconnectTimer)
  if (watchdogTimer) clearInterval(watchdogTimer)
  if (switchFallbackTimer) clearTimeout(switchFallbackTimer)
  reconnectTimer = null
  watchdogTimer = null
  switchFallbackTimer = null
  switchPending = false
  try { if (sock) sock.close() } catch (_) { /* ignore */ }
  sock = null
  subs.clear()
  lastSeq.clear()
  baselined.clear()
  streams.clear()
  replay.clear()
  for (const st of resumeStates.values()) if (st.timer) clearTimeout(st.timer)
  resumeStates.clear()
  sessionStatusHandlers.clear()
}

// 测试用：读当前内部状态（不给生产代码用）。
export function _wsDebugState() {
  return {
    port,
    channelMode,
    subs: [...subs],
    lastSeq: Object.fromEntries(lastSeq),
    streams: snapshotStreams(),
    replaying: [...replay.keys()],
    connected: !!sock && sock.readyState === 1,
    resumePending: [...resumeStates.entries()].filter(([, v]) => v.pending).map(([k]) => k),
    resumeAttempts: Object.fromEntries([...resumeStates].map(([k, v]) => [k, v.attempts])),
  }
}

// 强制断开当前连接（不触发退避重连之外的状态）—— 真机闸门用来制造「断线」场景。
export function _wsForceClose() {
  if (!sock) return false
  try { sock.close() } catch (_) { /* ignore */ }
  return true
}

// 真机调试钩子：把 WS 状态挂到 window（CEF 里没法 import 模块，只能从页面取值）。
// 🔴 只读状态 + 强制断线，不暴露任何写能力。
if (typeof window !== 'undefined') {
  window.__memocWs = {
    state: _wsDebugState,
    close: _wsForceClose,
  }
}
