// selftest-bridgeruntime.mjs —— 「会话先登记到后端运行时、再 chat_start」契约自检。
// 跑法（webui 目录）：
//   ./node_modules/.bin/esbuild selftest-bridgeruntime.mjs --bundle --platform=node --format=esm --outfile=tmp/bridgeruntime.bundle.mjs && node tmp/bridgeruntime.bundle.mjs
globalThis.window = {
  addEventListener() {}, removeEventListener() {},
  onCppEvent: null, onCppResult: null,
}
// 🔴 bridge_core / bridge_chat 在模块顶层就装 window.onCppEvent / onCppResult ⇒ 必须先塞最小 window 桩再 import。

const { bridgeChatStart, ensureRuntimeSession } = await import('./src/lib/bridge.js')

let passed = 0
let failed = 0

function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) { passed++; console.log(`PASS  ${name}`) }
  else { failed++; console.log(`FAIL  ${name}  => 实际 ${a} / 期望 ${e}`) }
}

// 装桥桩：记录命令顺序，按 responder 给回包（异步回，走真实的 window.onCppResult 通道）。
async function withBridge(responder, fn) {
  const calls = []
  globalThis.window.cppBridge = (cmd, a, b, c, sid) => {
    calls.push({ cmd, sid })
    const res = responder ? responder(cmd) : { ok: true }
    setTimeout(() => {
      if (typeof window.onCppResult === 'function') {
        window.onCppResult(Object.assign({}, res, { sessionId: sid, reqId: c }))
      }
    }, 0)
  }
  try { return await fn(calls) } finally { delete globalThis.window.cppBridge }
}

// 等条件成立（固定 sleep 会假红）。
async function waitFor(fn, timeoutMs = 2000) {
  const t0 = Date.now()
  while (Date.now() - t0 < timeoutMs) {
    if (fn()) return true
    await new Promise((r) => setTimeout(r, 5))
  }
  return !!fn()
}

// 发一条 finish 事件，让 chat_start 的收口等待器收口（否则 promise 一直挂着）。
function deliverFinish(sid) {
  window.onCppEvent({ t: 'finish', sid, ok: true, summary: 'done' })
}

// 等 promise 收口；超时按 'timeout' 记（不挂死整个自检）。
function settleWithin(p, ms = 2000) {
  return Promise.race([
    p.then(() => 'ok', (e) => 'err:' + ((e && e.message) || e)),
    new Promise((r) => setTimeout(() => r('timeout'), ms)),
  ])
}

console.log('=== ① chat_start 之前先登记会话（create_session） ===')
await withBridge(null, async (calls) => {
  const p = bridgeChatStart('你好', '1_sid_a', {})
  await waitFor(() => calls.some((c) => c.cmd === 'chat_start'))
  deliverFinish('1_sid_a')
  const r = await settleWithin(p)
  check('登记/先发 create_session 再发 chat_start',
    calls.map((c) => c.cmd), ['create_session', 'chat_start'])
  check('登记/本轮正常收口', r, 'ok')
})

console.log('=== ② 同一 sid 只登记一次（不每条消息都打桥） ===')
await withBridge(null, async (calls) => {
  const p1 = bridgeChatStart('一', '1_sid_b', {})
  await waitFor(() => calls.some((c) => c.cmd === 'chat_start'))
  deliverFinish('1_sid_b')
  await settleWithin(p1)
  const p2 = bridgeChatStart('二', '1_sid_b', {})
  await waitFor(() => calls.filter((c) => c.cmd === 'chat_start').length === 2)
  deliverFinish('1_sid_b')
  await settleWithin(p2)
  check('登记/同一 sid 只发一次 create_session',
    calls.filter((c) => c.cmd === 'create_session').length, 1)
  check('登记/两条消息都发了 chat_start',
    calls.filter((c) => c.cmd === 'chat_start').length, 2)
})

console.log('=== ③ 登记失败不阻断 chat_start ===')
await withBridge((cmd) => (cmd === 'create_session' ? { ok: false, msg: 'boom' } : { ok: true }), async (calls) => {
  const p = bridgeChatStart('三', '1_sid_c', {})
  await waitFor(() => calls.some((c) => c.cmd === 'chat_start'))
  deliverFinish('1_sid_c')
  const r = await settleWithin(p)
  check('登记/create_session 失败后 chat_start 照样发出',
    calls.map((c) => c.cmd), ['create_session', 'chat_start'])
  check('登记/登记失败不阻断本轮', r, 'ok')
})

console.log('=== ④ 登记失败可重试（撤掉标记 → 下一条消息重新登记） ===')
await withBridge((cmd) => (cmd === 'create_session' ? { ok: false, msg: 'boom' } : { ok: true }), async (calls) => {
  const first = ensureRuntimeSession('1_sid_e')
  check('登记/首次登记返回 true（命令已发出）', first, true)
  await waitFor(() => calls.some((c) => c.cmd === 'create_session'))
  await new Promise((r) => setTimeout(r, 30))   // 等异步失败处理（撤标记）
  const second = ensureRuntimeSession('1_sid_e')
  check('登记/失败后重试返回 true（重新发出）', second, true)
  check('登记/失败后重试真的又发了一次 create_session',
    calls.filter((c) => c.cmd === 'create_session').length, 2)
})

console.log('=== ⑤ 已登记的 sid 不重复登记 ===')
await withBridge(null, async (calls) => {
  const a = ensureRuntimeSession('1_sid_f')
  const b = ensureRuntimeSession('1_sid_f')
  check('登记/首次返回 true', a, true)
  check('登记/已登记的 sid 再调返回 false（不重复发）', b, false)
  check('登记/只发了一次 create_session',
    calls.filter((c) => c.cmd === 'create_session').length, 1)
})

console.log(`\n${passed} passed, ${failed} failed`)
process.exit(failed ? 1 : 0)

//
// 背景（2026-10-25 回归）：删 SSE 事件通道（dccf52b）时把 chat_start 之前那句
//   bridgeCreateSession(sid) 连带删了（当时只为拿 http_events_port）⇒ 后端运行时
//   SessionRegistry 不认识 Rail 建的会话 ⇒ chat_start 一律回 "session not found"
//   ⇒ 界面上表现为「发不出消息」。本文件锁住这条契约。
// 覆盖：①chat_start 之前先发 create_session ②同一 sid 只登记一次
//      ③登记失败不阻断 chat_start（后端回 ok:false 也算失败）④登记失败可重试 ⑤已登记不重复登记。
// 🔴 登记是**只发命令、不等回包**（见 bridge_chat.ensureRuntimeSession 的注释）⇒
//    「先发 create_session 再发 chat_start」靠的是桥命令按发送顺序处理。

