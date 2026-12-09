// ws_transport.test.mjs —— WS 事件通道（前端侧）契约测试
//
// 锁八件事（每条都能被变异测试打红）：
import { createServer } from 'vite'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

let pass = 0
let fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++
    failures.push(name + (detail ? ' — ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? ' — ' + detail : ''))
  }
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

// 轮询等待条件成立（vite SSR 首次 WS 往返可能几百毫秒 ⇒ 固定 sleep 会假红）。
async function waitFor(fn, timeoutMs = 4000) {
  const t0 = Date.now()
  while (Date.now() - t0 < timeoutMs) {
    if (fn()) return true
    await sleep(20)
  }
  return !!fn()
}

// ---- 假 WebSocket ----
class FakeWs {
  constructor(url) {
    this.url = url
    this.readyState = 0
    this.sent = []
    FakeWs.instances.push(this)
    setTimeout(() => { this.readyState = 1; if (this.onopen) this.onopen() }, 0)
  }
  send(data) {
    const m = JSON.parse(data)
    m.at = Date.now()
    this.sent.push(m)
    // 真服务端收到客户端 ping 会回 pong（同步屏障用）⇒ 假服务端照做（延迟 25ms，
    // 好让测试能在「连接已开、pong 还没来」的窗口里插一次订阅）。
    if (m.t === 'ping') setTimeout(() => this.deliver({ t: 'pong' }), 25)
  }
  close() { if (this.readyState === 3) return; this.readyState = 3; if (this.onclose) this.onclose() }
  deliver(obj) { if (this.onmessage) this.onmessage({ data: JSON.stringify(obj) }) }
  sentOf(t) { return this.sent.filter((m) => m.t === t) }
}
FakeWs.instances = []

// ---- 假桥（CEF 不可用时的替身）----
const bridgeCalls = []
const winListeners = new Map()
globalThis.window = {
  cppBridge(cmd, argsJson, _b, reqId, sessionId) {
    let params = {}
    try { params = JSON.parse(argsJson || '{}') } catch (_) { params = {} }
    bridgeCalls.push({ cmd, params, reqId, sessionId })
    const res = { ok: true, reqId: Number(reqId), sessionId }
    if (cmd === 'event_server_info') { res.ws_enabled = true; res.port = 45678; res.ws_token = 'tok123' }
    setTimeout(() => {
      if (globalThis.window.onCppResult) globalThis.window.onCppResult(res)
    }, 0)
  },
  // 页面生命周期钩子（pagehide / pageshow）—— 传输层在 import 时就注册 ⇒ 必须先有这两个方法。
  addEventListener(type, fn) {
    if (!winListeners.has(type)) winListeners.set(type, [])
    winListeners.get(type).push(fn)
  },
  removeEventListener(type, fn) {
    const list = winListeners.get(type) || []
    const i = list.indexOf(fn)
    if (i >= 0) list.splice(i, 1)
  },
  dispatchEvent(ev) {
    for (const fn of [...(winListeners.get(ev.type) || [])]) fn(ev)
  },
}


// 起 vite dev server（随机端口）
async function startServer() {
  const server = await createServer({
    root: webuiRoot,
    configFile: path.join(webuiRoot, 'vite.config.js'),
    server: { host: '127.0.0.1', port: 0, strictPort: false, probePort: false },
  })
  await server.listen()
  const addr = server.httpServer.address()
  const port = typeof addr === 'object' && addr ? addr.port : server.config.server.port
  console.log(`vite dev @ http://127.0.0.1:${port}`)
  return { server }
}

    //   ① 启动：问后端要端口（event_server_info）→ 连 ws://127.0.0.1:<port>/ws；
    //      连上后让后端把事件出口切到 WS（set_event_channel mode=ws）。
    // ---- ① 启动：问端口 → 连 ws ----
async function testWsStartup(ctx) {
  const { ws } = ctx
    // 先订阅（连接还没建）
    ws.wsSubscribe('s1')
    check('启动/初始通道是 cef（WS 没连上前不夺权）', ws.wsChannelMode() === 'cef', ws.wsChannelMode())

    await ws.startWsTransport()
    await sleep(5)
    // 启动期竞态窗口：连接已开、但 pong 还没回来（通道尚未切到 ws）⇒ 此时的订阅也必须发出去。
    ws.wsSubscribe('s-race')
    const switched = await waitFor(() => ws.wsChannelMode() === 'ws')
    check('启动/调了 event_server_info', bridgeCalls.some((c) => c.cmd === 'event_server_info'),
      JSON.stringify(bridgeCalls.map((c) => c.cmd)))
    check('启动/连的是 ws://127.0.0.1:45678/ws（带握手令牌）',
      FakeWs.instances.length === 1 && FakeWs.instances[0].url === 'ws://127.0.0.1:45678/ws?token=tok123',
      FakeWs.instances.map((i) => i.url).join(','))
  ctx.sock = FakeWs.instances[0]
  const sock = ctx.sock
    check('启动/切通道前先发 ping（同步屏障：等 pong 才切）',
      sock.sentOf('ping').length === 1, JSON.stringify(sock.sent))
    check('启动期竞态/通道还没切时订阅 sid ⇒ sub 照样发出去',
      sock.sentOf('sub').some((m) => m.sid === 's-race'), JSON.stringify(sock.sent))
    check('启动/连上后切到 ws 通道', switched, ws.wsChannelMode())
    check('启动/切通道时通知后端 set_event_channel mode=ws',
      bridgeCalls.some((c) => c.cmd === 'set_event_channel' && c.params.mode === 'ws'),
      JSON.stringify(bridgeCalls.filter((c) => c.cmd === 'set_event_channel')))
    check('订阅/连接建立后发 sub', sock.sentOf('sub').some((m) => m.sid === 's1'),
      JSON.stringify(sock.sent))
}

    //   ③ 幂等：seq ≤ 已收最大 seq ⇒ 丢弃（重复投递不渲染两次）。
    // ---- ③ 幂等：重复 seq 丢弃 ----
async function testWsIdempotent(ctx) {
  const { gotEvents, sock } = ctx
    sock.deliver({ t: 'ev', sid: 's1', seq: 1, ev: { t: 'content', sid: 's1', text: 'a' } })
    await sleep(10)
    check('事件/第一条派发', gotEvents.length === 1 && gotEvents[0].sid === 's1',
      JSON.stringify(gotEvents))
    sock.deliver({ t: 'ev', sid: 's1', seq: 1, ev: { t: 'content', sid: 's1', text: 'a' } })
    await sleep(10)
    check('幂等/重复 seq 被丢弃', gotEvents.length === 1, 'len=' + gotEvents.length)
}

    //   ④ 缺口：seq 不连续 ⇒ **不派发**，发 resume 让服务端补发。
    // ---- ④ 缺口：不派发 + 发 resume ----
async function testWsGap(ctx) {
  const { gotEvents, sock } = ctx
    sock.deliver({ t: 'ev', sid: 's1', seq: 3, ev: { t: 'content', sid: 's1', text: 'c' } })
    await sleep(10)
    check('缺口/seq 不连续的事件不派发', gotEvents.length === 1, 'len=' + gotEvents.length)
    check('缺口/发 resume 且 since=最后收到的 seq',
      sock.sentOf('resume').some((m) => m.sid === 's1' && m.since === 1),
      JSON.stringify(sock.sentOf('resume')))
    // 服务端补发 seq=2 ⇒ 连续 ⇒ 派发
    sock.deliver({ t: 'ev', sid: 's1', seq: 2, ev: { t: 'content', sid: 's1', text: 'b' } })
    await sleep(10)
    check('缺口/补发后连续事件正常派发', gotEvents.length === 2, 'len=' + gotEvents.length)
}

    //   ⑤ 永久缺口：服务端回 gap ⇒ 触发 onGap（上层转 DB 对账）。
    // ---- ⑤ 永久缺口：服务端回 gap ⇒ onGap ----
async function testWsPermanentGap(ctx) {
  const { gotGaps, sock } = ctx
    sock.deliver({ t: 'gap', sid: 's1', from: 4, to: 9 })
    await sleep(10)
    check('缺口/服务端 gap 触发 onGap（上层转 DB 对账）',
      gotGaps.length === 1 && gotGaps[0].sid === 's1' && gotGaps[0].from === 4,
      JSON.stringify(gotGaps))
}

    // ---- 心跳：服务端 ping ⇒ 客户端回 pong ----
async function testWsHeartbeat(ctx) {
  const { sock } = ctx
    sock.deliver({ t: 'ping' })
    await sleep(10)
    check('心跳/收到服务端 ping ⇒ 回 pong', sock.sentOf('pong').length === 1,
      JSON.stringify(sock.sentOf('pong')))
}

    //   ⑥ 断线：连接断开 ⇒ 退回 CEF 桥 + 退避重连（1s→2s→…→10s 封顶）。
    // ---- ⑥ 断线：退回 cef + 退避重连 ----
async function testWsReconnect(ctx) {
  const { ws, gotEvents, sock } = ctx
    sock.close()
    await sleep(20)
    check('断线/退回 cef 通道（不哑掉界面）', ws.wsChannelMode() === 'cef', ws.wsChannelMode())
    check('断线/通知后端切回 cef',
      bridgeCalls.some((c) => c.cmd === 'set_event_channel' && c.params.mode === 'cef'),
      JSON.stringify(bridgeCalls.filter((c) => c.cmd === 'set_event_channel')))

    // 第一次退避 1s
    await sleep(1200)
    check('断线/退避后自动重连', FakeWs.instances.length === 2, 'instances=' + FakeWs.instances.length)
  ctx.sock2 = FakeWs.instances[1]
  const sock2 = ctx.sock2
    await waitFor(() => ws.wsChannelMode() === 'ws')
    check('重连/用 resume 续传（带最后 seq）',
      sock2.sentOf('resume').some((m) => m.sid === 's1' && m.since === 2),
      JSON.stringify(sock2.sent))
    check('重连/重连后通道切回 ws', ws.wsChannelMode() === 'ws', ws.wsChannelMode())

    // 重连后继续收事件（续传游标还在）
    sock2.deliver({ t: 'ev', sid: 's1', seq: 3, ev: { t: 'content', sid: 's1', text: 'c' } })
    await sleep(10)
    check('重连/续传后事件照常派发', gotEvents.length === 3, 'len=' + gotEvents.length)
}

    // ---- 退订 ----
async function testWsUnsubscribe(ctx) {
  const { ws, sock2 } = ctx
    ws.wsUnsubscribe('s1')
    check('退订/发 unsub', sock2.sentOf('unsub').some((m) => m.sid === 's1'),
      JSON.stringify(sock2.sent))
}

    //   ⑦ hello：服务端告知活跃流 ⇒ 自动订阅那些 sid + 订阅者拿到流快照（last/round）。
    // ---- ⑦ hello 帧：服务端告知活跃流 ⇒ 自动订阅 + 订阅者能拿到快照 ----
async function testWsHello(ctx) {
  const { ws, sock2 } = ctx
    const helloSeen = []
    ws.onWsHello((snap) => helloSeen.push(snap))
    sock2.deliver({ t: 'hello', streams: { sLive: { last: 7, round: 3 } } })
    await sleep(10)
    check('hello/收到 hello 后自动订阅活跃 sid（后台会话也收得到事件）',
      sock2.sentOf('sub').some((m) => m.sid === 'sLive'), JSON.stringify(sock2.sent))
    check('hello/流快照记下来了（last / round）',
      ws.wsStreams().sLive && ws.wsStreams().sLive.last === 7 && ws.wsStreams().sLive.round === 3,
      JSON.stringify(ws.wsStreams()))
    check('hello/onWsHello 回调拿到快照', helloSeen.length === 1 && helloSeen[0].sLive?.round === 3,
      JSON.stringify(helloSeen))
    // 晚注册的订阅者也要拿到快照（竞态：握手早于订阅）。
    const helloLate = []
    ws.onWsHello((snap) => helloLate.push(snap))
    check('hello/晚注册的订阅者也能拿到已收到的快照',
      helloLate.length === 1 && helloLate[0].sLive?.last === 7, JSON.stringify(helloLate))
}

    //   ⑧ 接管补发：wsResumeFrom ⇒ 补发的帧只给接管方；resuming 重置游标；resumed 后回正常派发。
    // ---- ⑧ 接管补发：wsResumeFrom ⇒ 补发的帧只给接管方，游标在 resuming 时重置 ----
async function testWsTakeoverReplay(ctx) {
  const { ws, gotEvents, sock2 } = ctx
    const replayed = []
    const beforeReplay = gotEvents.length
    ws.wsResumeFrom('sTake', (ev, sid) => replayed.push({ ev, sid }))
    check('接管/发 resume（since=0 ⇒ 服务端按当前轮起点裁剪）',
      sock2.sentOf('resume').some((m) => m.sid === 'sTake' && m.since === 0),
      JSON.stringify(sock2.sentOf('resume')))
    // 先让普通通道收到一条该 sid 的事件（游标被推到最新）⇒ 补发来的旧帧不能被当重复丢掉。
    sock2.deliver({ t: 'ev', sid: 'sTake', seq: 10, ev: { t: 'content', sid: 'sTake', text: 'live' } })
    await sleep(10)
    sock2.deliver({ t: 'resuming', sid: 'sTake', from: 0 })
    sock2.deliver({ t: 'ev', sid: 'sTake', seq: 1, ev: { t: 'content', sid: 'sTake', text: 'a' } })
    sock2.deliver({ t: 'ev', sid: 'sTake', seq: 2, ev: { t: 'content', sid: 'sTake', text: 'b' } })
    sock2.deliver({ t: 'resumed', sid: 'sTake', to: 2 })
    await sleep(10)
    check('接管/补发的帧交给接管方（重建占位正文）', replayed.length === 3,
      'replayed=' + replayed.length)
    check('接管/补发期间不进普通派发（运行态面板不翻倍）', gotEvents.length === beforeReplay,
      'before=' + beforeReplay + ' now=' + gotEvents.length)
    check('接管/补发的帧按 seq 升序交付（正文顺序不乱）',
      replayed.length === 3 && replayed[0].ev.text === 'a' && replayed[1].ev.text === 'b' &&
        replayed[2].ev.text === 'live',
      JSON.stringify(replayed.map((r) => r.ev.text)))
    // 补发结束后回到正常派发。
    sock2.deliver({ t: 'ev', sid: 'sTake', seq: 3, ev: { t: 'content', sid: 'sTake', text: 'c' } })
    await sleep(10)
    check('接管/resumed 之后回到普通派发', gotEvents.length === beforeReplay + 1,
      'now=' + gotEvents.length)
}

    //   ⑩ 接管请求发在 socket 未就绪时 ⇒ 连接就绪后补发（接管请求不能丢）。
    // ---- ⑩ 接管请求发在 socket 未就绪时 ⇒ 连接就绪后补发（请求不能丢）----
async function testWsTakeoverPending(ctx) {
  const { ws, sock2 } = ctx
    const lateReplay = []
    // 断开 ⇒ 进入退避窗口（socket 未就绪）
    sock2.close()
    await sleep(20)
    const lateSent = ws.wsResumeFrom('sLate', (ev, sid) => lateReplay.push({ ev, sid }))
    check('接管/socket 未就绪时接管请求发不出去（返回 false）', lateSent === false, 'ret=' + lateSent)
    // 等退避重连
    await sleep(1300)
  ctx.sock3 = FakeWs.instances[FakeWs.instances.length - 1]
  const sock3 = ctx.sock3
    check('接管/socket 未就绪时发的接管请求在连上后补发（resume since=0）',
      sock3.sentOf('resume').some((m) => m.sid === 'sLate' && m.since === 0),
      JSON.stringify(sock3.sent))
    sock3.deliver({ t: 'resuming', sid: 'sLate', from: 0 })
    sock3.deliver({ t: 'ev', sid: 'sLate', seq: 1, ev: { t: 'content', sid: 'sLate', text: 'late' } })
    sock3.deliver({ t: 'resumed', sid: 'sLate', to: 1 })
    await sleep(10)
    check('接管/补发窗口外发的接管请求也能拿到正文',
      lateReplay.length === 1 && lateReplay[0].ev.text === 'late',
      JSON.stringify(lateReplay))
}

    //   ⑬ gap 帧 ⇒ 游标抬到 to（缺口覆盖下一条 ⇒ 后续补发帧才接得上）。
    // ---- ⑬ gap 帧 ⇒ 游标抬到 to ----
async function testWsGapCursorAdvance(ctx) {
  const { ws, gotEvents, sock3: sock } = ctx
  const sid = 'sGapAdv'
  sock.deliver({ t: 'ev', sid, seq: 1, ev: { t: 'content', sid, text: 'a' } })
  await sleep(10)
  const before = ws._wsDebugState().lastSeq[sid]
  check('gap 帧/收到缺口前游标 = 1', before === 1, 'actual=' + JSON.stringify(before) + ' expected=1')
  sock.deliver({ t: 'gap', sid, from: 2, to: 9 })
  await sleep(10)
  const after = ws._wsDebugState().lastSeq[sid]
  check('gap 帧/缺口覆盖下一条 ⇒ 游标抬到 to（不留永远补不回来的洞）',
    after === 9, 'actual=' + JSON.stringify(after) + ' expected=9')
  const n = gotEvents.length
  sock.deliver({ t: 'ev', sid, seq: 10, ev: { t: 'content', sid, text: 'j' } })
  await sleep(10)
  check('gap 帧/抬完游标后补发帧接得上（连续 ⇒ 派发）',
    gotEvents.length === n + 1, 'actual=' + gotEvents.length + ' expected=' + (n + 1))
}

    //   ⑭ resuming 的 from 小于当前游标 ⇒ 游标不许后退（后退 ⇒ 补发帧被当重复丢掉 ⇒ 永远追不上）。
    // ---- ⑭ resuming 不许把游标拉回去 ----
async function testWsResumeNoRegression(ctx) {
  const { ws, sock3: sock } = ctx
  const sid = 'sNoBack'
  sock.deliver({ t: 'ev', sid, seq: 20, ev: { t: 'content', sid, text: 'live' } })
  await sleep(10)
  sock.deliver({ t: 'resuming', sid, from: 5 })
  await sleep(10)
  const after = ws._wsDebugState().lastSeq[sid]
  check('resuming/from(5) 小于当前游标(20) ⇒ 游标不后退',
    after === 20, 'actual=' + JSON.stringify(after) + ' expected=20')
  sock.deliver({ t: 'ev', sid, seq: 21, ev: { t: 'content', sid, text: 'u' } })
  await sleep(10)
  const now = ws._wsDebugState().lastSeq[sid]
  check('resuming/游标不后退 ⇒ 随后的实时帧仍然连续派发',
    now === 21, 'actual=' + JSON.stringify(now) + ' expected=21')
}

    //   ⑮ 连续缺口 ⇒ 补发请求带指数退避；在途时（未回 resumed）不并发发第二个 resume。
    // ---- ⑮ 补发：退避 + 在途互斥 ----
async function testWsResumeBackoff(ctx) {
  const { sock3: sock } = ctx
  const sid = 'sBackoff'
  const resumes = () => sock.sentOf('resume').filter((m) => m.sid === sid)
  sock.deliver({ t: 'ev', sid, seq: 1, ev: { t: 'content', sid, text: 'a' } })
  await sleep(10)
  sock.deliver({ t: 'ev', sid, seq: 5, ev: { t: 'content', sid, text: 'e' } })
  await sleep(10)
  check('退避/第一次缺口立即发补发（since=1）',
    resumes().length === 1 && resumes()[0].since === 1, JSON.stringify(resumes()))
  sock.deliver({ t: 'ev', sid, seq: 6, ev: { t: 'content', sid, text: 'f' } })
  sock.deliver({ t: 'ev', sid, seq: 7, ev: { t: 'content', sid, text: 'g' } })
  await sleep(10)
  check('退避/补发在途（还没收到 resumed）⇒ 不并发发第二个 resume',
    resumes().length === 1, 'actual=' + resumes().length + ' expected=1')
  sock.deliver({ t: 'resumed', sid })
  sock.deliver({ t: 'ev', sid, seq: 8, ev: { t: 'content', sid, text: 'h' } })
  await sleep(40)
  check('退避/重试不是立刻发（100ms 退避未到）', resumes().length === 1,
    'actual=' + resumes().length + ' expected=1')
  await waitFor(() => resumes().length >= 2, 1000)
  const gap1 = resumes().length >= 2 ? resumes()[1].at - resumes()[0].at : -1
  check('退避/第二次补发带退避（间隔 >= 100ms）',
    resumes().length === 2 && gap1 >= 90, 'actual=' + gap1 + 'ms expected=>=100ms')
  sock.deliver({ t: 'resumed', sid })
  sock.deliver({ t: 'ev', sid, seq: 9, ev: { t: 'content', sid, text: 'i' } })
  await waitFor(() => resumes().length >= 3, 1000)
  const gap2 = resumes().length >= 3 ? resumes()[2].at - resumes()[1].at : -1
  check('退避/退避时长递增（第二级 >= 200ms 且比上一级长）',
    resumes().length === 3 && gap2 >= 180 && gap2 > gap1,
    'actual=' + gap2 + 'ms expected=>=200ms')
}

    //   ⑯ 重试超过上限 ⇒ 放弃补发、转 DB 对账（onGap），且不再继续发 resume。
    // ---- ⑯ 补发重试超上限 ⇒ 放弃并转 DB 对账 ----
async function testWsResumeGiveUp(ctx) {
  const { gotGaps, sock3: sock } = ctx
  const sid = 'sGiveUp'
  const resumes = () => sock.sentOf('resume').filter((m) => m.sid === sid)
  const gapsBefore = gotGaps.length
  sock.deliver({ t: 'ev', sid, seq: 1, ev: { t: 'content', sid, text: 'a' } })
  await sleep(10)
  for (let i = 0; i < 12; i++) {
    const n = resumes().length
    sock.deliver({ t: 'ev', sid, seq: 50 + i, ev: { t: 'content', sid, text: 'x' } })
    sock.deliver({ t: 'resumed', sid })
    await waitFor(() => resumes().length > n || gotGaps.length > gapsBefore, 3000)
    if (gotGaps.length > gapsBefore) break
  }
  const g = gotGaps[gotGaps.length - 1]
  check('补发上限/重试超限 ⇒ 触发 onGap（上层转 DB 对账）',
    gotGaps.length === gapsBefore + 1 && !!g && g.sid === sid, JSON.stringify(g))
  check('补发上限/放弃时给出的缺口范围 = (游标+1, 游标)',
    !!g && g.from === 2 && g.to === 1, JSON.stringify(g))
  const n = resumes().length
  check('补发上限/总补发次数 = 1 次首发 + 5 次重试', n === 6, 'actual=' + n + ' expected=6')
  sock.deliver({ t: 'ev', sid, seq: 999, ev: { t: 'content', sid, text: 'z' } })
  await sleep(60)
  check('补发上限/放弃后不再发 resume（前端不再无限追问）',
    resumes().length === n, 'actual=' + resumes().length + ' expected=' + n)
}

    //   ⑪ 会话状态广播：t=session_status ⇒ 一次性给出「正在对话」的清单（不在清单里 = 不在对话中）。
    // ---- ⑪ 会话状态广播（进程级）：清单只留「对话中」的会话 ----
async function testSessionStatus(ctx) {
  const { ws, sock3 } = ctx
  const got = []
  const off = ws.onSessionStatus((ids) => got.push(ids))
  sock3.deliver({ t: 'session_status', sessions: [{ sid: 'sA', st: 1 }, { sid: 'sB', st: 2 }] })
  await sleep(20)
  check('会话状态/收到一次性推送的清单', got.length === 1, 'got=' + JSON.stringify(got))
  check('会话状态/只保留「对话中」（st=1）的会话',
    got.length === 1 && got[0].length === 1 && got[0][0] === 'sA', JSON.stringify(got))
  sock3.deliver({ t: 'session_status', sessions: [] })
  await sleep(20)
  check('会话状态/空清单 ⇒ 都不在对话中（前端据此自愈陈旧值）',
    got.length === 2 && got[1].length === 0, JSON.stringify(got))
  off()
}

    //   ⑫ F2 兜底轮询的停轮条件：只有 finish 才停（其余事件只说明主通道还活着）。
    // ---- ⑫ 兜底轮询的停轮条件：只有 finish 才停 ----
async function testFallbackPollStopRule(ctx) {
  const { server } = ctx
  const se = await server.ssrLoadModule('/src/app/streamEvents.js')
  check('兜底轮询/finish 才停轮询', se.shouldStopFallbackPoll({ t: 'finish' }) === true)
  check('兜底轮询/content 不停轮询（只重置空闲计数）',
    se.shouldStopFallbackPoll({ t: 'content' }) === false)
  check('兜底轮询/idle 不停轮询', se.shouldStopFallbackPoll({ t: 'idle' }) === false)
  check('兜底轮询/log 不停轮询', se.shouldStopFallbackPoll({ t: 'log' }) === false)
  check('兜底轮询/空事件不停轮询', se.shouldStopFallbackPoll(null) === false)
}

    //   ⑨ 页面离开：pagehide ⇒ 立刻断开且不再退避重连（服务端不留半开连接）。
    // ---- ⑨ 页面离开：pagehide ⇒ 立刻断开，且不再退避重连 ----
async function testWsPageHide(ctx) {
  const { sock3 } = ctx
    const instancesBeforeHide = FakeWs.instances.length
    globalThis.window.dispatchEvent({ type: 'pagehide' })
    await sleep(20)
    check('页面离开/pagehide 立刻关闭连接（服务端马上释放，不等 TCP 超时）',
      sock3.readyState === 3, 'readyState=' + sock3.readyState)
    await sleep(1300)
    check('页面离开/不再退避重连（页面已经没了）',
      FakeWs.instances.length === instancesBeforeHide,
      'instances=' + FakeWs.instances.length)
}

async function main() {
  const { server } = await startServer()
  try {
    globalThis.WebSocket = FakeWs
    const ws = await server.ssrLoadModule('/src/lib/wsTransport.js')

    const gotEvents = []
    const gotGaps = []
    ws.onWsEvent((ev, sid) => gotEvents.push({ ev, sid }))
    ws.onWsGap((g) => gotGaps.push(g))

    const ctx = { ws, gotEvents, gotGaps, server }

    await testWsStartup(ctx)
    await testWsIdempotent(ctx)
    await testWsGap(ctx)
    await testWsPermanentGap(ctx)
    await testWsHeartbeat(ctx)
    await testWsReconnect(ctx)
    await testWsUnsubscribe(ctx)
    await testWsHello(ctx)
    await testWsTakeoverReplay(ctx)
    await testWsTakeoverPending(ctx)
    await testWsGapCursorAdvance(ctx)
    await testWsResumeNoRegression(ctx)
    await testWsResumeBackoff(ctx)
    await testWsResumeGiveUp(ctx)
    await testSessionStatus(ctx)
    await testFallbackPollStopRule(ctx)
    await testWsPageHide(ctx)

    ws.stopWsTransport()
  } finally {
    await server.close()
  }

  console.log(`\n${pass} passed, ${fail} failed`)
  if (fail) {
    console.log('失败项：')
    for (const f of failures) console.log('  - ' + f)
  }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error(e); process.exit(1) })

//   ② 订阅：有人订阅 sid ⇒ 连接建立后发 sub；重连时改发 resume(since=最后 seq)。
//
// 用法（在 webui/ 下）：node e2e/ws_transport.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
