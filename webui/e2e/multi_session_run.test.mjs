// multi_session_run.test.mjs —— 「多会话并行 + 切走不丢数据」的契约测试（per-sid 运行模型）
//
// 本文件锁五件事：
import { createServer } from 'vite'
import fs from 'fs'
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

// 假桥：只提供事件通道需要的两个口子。
// ⚠ window 只建一次：bridge_core / bridge_chat 在**模块加载时**把 onCppResult / onCppEvent
//   挂到 window 上，换 window 对象会让回调丢失。
function makeWindow() {
  return {
    sent: [],
    cppBridge(cmd, a, b, c, sid) { this.sent.push({ cmd, sid }) },
    onCppResult: null,
    onCppEvent: null,
  }
}

// uipc 事件样例（词表见 src/uipc/ui_event.h）。
const toolEv = (sid, name) => ({
  t: 'tool', sid, a: name || 'file_edit', desc: '改一个文件', target: 'a.txt',
  ok: true, ms: 12, r: 1, i: 1,
})
const contentEv = (sid, text) => ({ t: 'content', sid, text, r: 1 })
const roundEv = (sid, phase) => ({ t: 'round', sid, r: 1, phase, max: 8 })

// ① per-sid reducer：ensure 建模型 + 事件按 sid 路由（A 的数据不会跑到 B 上）。
function testReducerInit(rm) {
  const { initialRunModels, modelsReducer } = rm
  let st = initialRunModels()
  check('reducer/初始是空表', Object.keys(st.bySid).length === 0, JSON.stringify(Object.keys(st.bySid)))

  st = modelsReducer(st, { type: 'ensure', sid: 'A' })
  check('reducer/ensure 建模型', !!st.bySid.A && st.bySid.A.sid === 'A')
  check('reducer/新模型是空态', st.bySid.A.feed.length === 0 && st.bySid.A.round === 0)

  const stAfterEnsure = st
  st = modelsReducer(st, { type: 'ensure', sid: 'A' })
  check('reducer/ensure 已存在的 sid 不重置（同对象）', st === stAfterEnsure && st.bySid.A === stAfterEnsure.bySid.A)

  st = modelsReducer(st, { type: 'ev', sid: 'A', ev: roundEv('A', 'begin') })
  st = modelsReducer(st, { type: 'ev', sid: 'A', ev: toolEv('A', 'file_edit') })
  st = modelsReducer(st, { type: 'ev', sid: 'A', ev: contentEv('A', '你好') })
  check('reducer/tool 事件落到该 sid', st.bySid.A.feed.length === 1 && st.bySid.A.feed[0].name === 'file_edit')
  check('reducer/content 事件落到该 sid', st.bySid.A.chars === 2, 'chars=' + st.bySid.A.chars)
  check('reducer/round 事件落到该 sid', st.bySid.A.round === 1 && st.bySid.A.active === true)
  check('reducer/运行中带计时起点', st.bySid.A.startedAtMs > 0)
  return st
}

// ① per-sid reducer：切到 B / 切回 A：各 sid 的数据互不串台，未知 sid 的事件也不丢。
function testReducerSwitch(rm, st) {
  const { modelsReducer } = rm
  //   ① per-sid reducer：事件按 sid 路由，A 的数据不会跑到 B 上；
  // ---- 切到 B：A 的数据必须原地不动 ----
  const aBefore = st.bySid.A
  st = modelsReducer(st, { type: 'ensure', sid: 'B' })
  check('reducer/切到 B 后 A 的 feed 还在', st.bySid.A.feed.length === 1)
  check('reducer/切到 B 后 A 的轮号还在', st.bySid.A.round === 1)
  check('reducer/切到 B 后 A 的计时起点还在', st.bySid.A.startedAtMs === aBefore.startedAtMs)
  check('reducer/切到 B 不动 A 的对象', st.bySid.A === aBefore)

  st = modelsReducer(st, { type: 'ev', sid: 'B', ev: toolEv('B', 'web_search') })
  check('reducer/B 的事件进 B', st.bySid.B.feed.length === 1 && st.bySid.B.feed[0].name === 'web_search')
  check('reducer/B 的事件不影响 A', st.bySid.A.feed.length === 1 && st.bySid.A.feed[0].name === 'file_edit')
  check('reducer/B 有自己的轮次面', st.bySid.B.chars === 0 && st.bySid.B.active === false
    && st.bySid.A.chars === 2 && st.bySid.A.active === true,
    JSON.stringify({ b: { chars: st.bySid.B.chars, active: st.bySid.B.active }, a: { chars: st.bySid.A.chars, active: st.bySid.A.active } }))

  //   ③ 轮号 / 计时跨会话保留；
  // ---- 切回 A：数据还在 ----
  st = modelsReducer(st, { type: 'ensure', sid: 'A' })
  check('reducer/切回 A 数据还在', st.bySid.A.feed.length === 1 && st.bySid.A.round === 1)
  check('reducer/切回 A 不影响 B', st.bySid.B.feed.length === 1)

  // ---- 未知 sid 的事件不能丢（先建后应用）----
  st = modelsReducer(st, { type: 'ev', sid: 'C', ev: toolEv('C', 'exec') })
  check('reducer/未知 sid 的事件不丢', !!st.bySid.C && st.bySid.C.feed.length === 1)
  return st
}

// ① per-sid reducer：回灌（restoreRun / hydrateFeed / hydrateLogPage）的落点 + drop / reset 语义。
function testReducerHydrate(rm, st) {
  const { modelsReducer } = rm
  //   ④ 回灌（hydrateFeed / hydrateLogPage / restoreRun）打到**非当前** sid 时落在那个 sid 上；
  // ---- 回灌打到非当前 sid：落在那个 sid 上 ----
  st = modelsReducer(st, { type: 'restoreRun', sid: 'B', run: { round: 5, startedAtMs: 1234, active: true } })
  check('reducer/restoreRun 落在目标 sid', st.bySid.B.round === 5 && st.bySid.B.startedAtMs === 1234 && st.bySid.B.active === true)
  check('reducer/restoreRun 不污染别的 sid', st.bySid.A.round === 1 && st.bySid.A.active === true)

  const histRows = { feed: [{ key: 'h0', group: '文件', name: 'file_edit', round: 0, ok: true }], logs: [], alerts: [] }
  st = modelsReducer(st, { type: 'hydrateFeed', sid: 'B', rows: histRows })
  check('reducer/hydrateFeed 落在目标 sid', st.bySid.B.feed.some((r) => r.key === 'h0'))
  check('reducer/hydrateFeed 不污染别的 sid', !st.bySid.A.feed.some((r) => r.key === 'h0'))

  st = modelsReducer(st, { type: 'hydrateLogPage', sid: 'B', rows: { logs: [{ key: 'L1', content: 'x', log_type: 'other', status: 'ok' }], tree: null } })
  check('reducer/hydrateLogPage 落在目标 sid', st.bySid.B.dbLogs.length === 1)
  check('reducer/hydrateLogPage 不动 feed', st.bySid.B.feed.length === 2)

  // ---- drop：会话没了才删；其它 sid 不受影响 ----
  const stBeforeDrop = st
  st = modelsReducer(st, { type: 'drop', sid: 'C' })
  check('reducer/drop 删掉该 sid', !st.bySid.C)
  check('reducer/drop 不动其它 sid', st.bySid.A === stBeforeDrop.bySid.A && st.bySid.B === stBeforeDrop.bySid.B)
  check('reducer/drop 不存在的 sid 是空操作', modelsReducer(st, { type: 'drop', sid: 'ZZZ' }) === st)

  //   ② 切走不重置：ensure 已存在的 sid **不重置**（切走再切回数据还在）；
  // ---- per-sid 层没有 reset：切走不重置的根 ----
  const stBeforeReset = st
  st = modelsReducer(st, { type: 'reset', sid: 'A' })
  check('reducer/per-sid 层不认 reset（切走不重置）', st === stBeforeReset && st.bySid.A.feed.length === 1)
  return st
}

// ② 事件按 sid 路由（bridge 通道）：每个订阅者只收自己 sid 的事件。
async function testBridgeRouting(server, rm) {
  const { initialRunModels, modelsReducer } = rm
  const bridge = await server.ssrLoadModule('/src/lib/bridge_chat.js')
  const { onChatEvent } = bridge
  let wire = initialRunModels()
  const got = { A: 0, B: 0 }
  const offA = onChatEvent('A', (ev) => {
    got.A += 1
    wire = modelsReducer(wire, { type: 'ev', sid: 'A', ev })
  })
  const offB = onChatEvent('B', (ev) => {
    got.B += 1
    wire = modelsReducer(wire, { type: 'ev', sid: 'B', ev })
  })
  globalThis.window.onCppEvent(toolEv('A', 'file_edit'))
  check('bridge/事件按 sid 派发到对应订阅者', got.A === 1 && got.B === 0)
  check('bridge/派发后进了对应 sid 的模型', wire.bySid.A.feed.length === 1 && !wire.bySid.B)
  globalThis.window.onCppEvent(toolEv('B', 'web_search'))
  check('bridge/两个 sid 各自收各自的事件', got.A === 1 && got.B === 1)
  check('bridge/两个 sid 的模型互不串台', wire.bySid.A.feed[0].name === 'file_edit' && wire.bySid.B.feed[0].name === 'web_search')
  offA()
  offB()
}

// ③ hook 真跑（最小 hooks 运行时驱动真实代码）：契约 / 切换 / 计时回灌 / 兜底四段。
async function testHookRuntime(server) {
  const runtime = await server.ssrLoadModule('/e2e/hooks_runtime.mjs')
  const { __renderHook } = runtime
  const sw = await server.ssrLoadModule('/e2e/bridge_switchable.mjs')
  const { setGlobalOn } = sw
  const hookMod = await server.ssrLoadModule('/src/lib/useRunModels.js')
  const { useRunModels } = hookMod
  const { inst, aStarted } = testHookContract(__renderHook, useRunModels, setGlobalOn)
  testHookSwitching(inst, aStarted)
  await testHookTimerAndHydrate(inst)
  testHookGlobalFallback(__renderHook, useRunModels, setGlobalOn)
}

// ③ hook：返回契约 + A 的事件路由（per-sid 订阅进来的事件必须落到 A）。
function testHookContract(__renderHook, useRunModels, setGlobalOn) {
  // 进程级通道先关掉 ⇒ 事件**只能**靠 per-sid 订阅进来（下面的断言因此能锁住订阅覆盖度）。
  setGlobalOn(false)
  const inst = __renderHook((p) => useRunModels(p.sid), { sid: 'A' })
  const cur = () => inst.result
  check('hook/返回契约齐全', !!cur()
    && 'models' in cur() && 'model' in cur() && 'modelFor' in cur() && 'elapsed' in cur()
    && typeof cur().hydrateFeed === 'function' && typeof cur().hydrateLogPage === 'function'
    && typeof cur().restoreRun === 'function')
  check('hook/当前 sid 的模型已建好（ensure 生效）', !!cur().model && cur().model.sid === 'A')
  check('hook/未知 sid 的 modelFor 给空模型（不是 undefined）',
    !!cur().modelFor('ZZZ') && cur().modelFor('ZZZ').sid === 'ZZZ'
    && Array.isArray(cur().modelFor('ZZZ').feed) && cur().modelFor('ZZZ').feed.length === 0)

  // A 产生事件（真实通道：window.onCppEvent → bridge 按 sid 派发 → hook 的订阅 → reducer）
  globalThis.window.onCppEvent(roundEv('A', 'begin'))
  globalThis.window.onCppEvent(toolEv('A', 'file_edit'))
  globalThis.window.onCppEvent(contentEv('A', '你好'))
  check('hook/A 的事件进了 A 的模型', cur().modelFor('A').feed.length === 1
    && cur().modelFor('A').feed[0].name === 'file_edit' && cur().modelFor('A').chars === 2)
  check('hook/A 的轮次/运行态在', cur().modelFor('A').round === 1 && cur().modelFor('A').active === true)
  const aStarted = cur().modelFor('A').startedAtMs
  check('hook/A 带计时起点', aStarted > 0)
  return { inst, aStarted }
}

// ③ hook：切到 B / 切回 A；后台会话继续产生事件 ⇒ 切走不丢数据。
function testHookSwitching(inst, aStarted) {
  const cur = () => inst.result
  // 切到 B：A 的数据必须原地不动
  inst.rerender({ sid: 'B' })
  check('hook/切到 B 后 A 的 feed 还在', cur().modelFor('A').feed.length === 1)
  check('hook/切到 B 后 A 的轮号/计时还在',
    cur().modelFor('A').round === 1 && cur().modelFor('A').startedAtMs === aStarted)
  check('hook/切到 B 后 model 指向 B', cur().model.sid === 'B')

  // B 产生自己的事件
  globalThis.window.onCppEvent(toolEv('B', 'web_search'))
  check('hook/B 的事件进 B 的模型', cur().modelFor('B').feed.length === 1
    && cur().modelFor('B').feed[0].name === 'web_search')
  check('hook/B 的事件不影响 A', cur().modelFor('A').feed.length === 1
    && cur().modelFor('A').feed[0].name === 'file_edit')

  // 后台会话 A 继续产生事件 ⇒ 切走后事件不丢
  globalThis.window.onCppEvent(toolEv('A', 'exec'))
  check('hook/切走后 A 的事件照样进 A 的模型', cur().modelFor('A').feed.length === 2
    && cur().modelFor('A').feed[1].name === 'exec')

  // 切回 A
  inst.rerender({ sid: 'A' })
  check('hook/切回 A 数据还在', cur().modelFor('A').feed.length === 2)
  check('hook/切回 A 后 model 指向 A', cur().model.sid === 'A' && cur().model.feed.length === 2)
}

// ③ hook：计时器推进 + 回灌打到非当前 sid。
async function testHookTimerAndHydrate(inst) {
  const cur = () => inst.result
  // 计时器：任一 sid 在跑 ⇒ elapsed 推进（等一个 tick）
  await new Promise((r) => setTimeout(r, 1100))
  check('hook/在跑时 elapsed 推进', cur().elapsed > 0, 'elapsed=' + cur().elapsed)

  // 回灌打到**非当前** sid：落在那个 sid 上
  inst.rerender({ sid: 'B' })
  cur().hydrateFeed({ feed: [{ key: 'h0', group: '文件', name: 'file_edit', round: 0, ok: true }], logs: [], alerts: [] }, 'A')
  check('hook/hydrateFeed 打到非当前 sid 落在那个 sid', cur().modelFor('A').feed.some((r) => r.key === 'h0'))
  check('hook/hydrateFeed 不动当前 sid', !cur().modelFor('B').feed.some((r) => r.key === 'h0'))
  const bBefore = cur().modelFor('B')
  cur().restoreRun({ round: 7, startedAtMs: 4242, active: false }, 'A')
  check('hook/restoreRun 打到非当前 sid 落在那个 sid',
    cur().modelFor('A').round === 7 && cur().modelFor('A').startedAtMs === 4242)
  check('hook/restoreRun 不动当前 sid',
    cur().modelFor('B').round === bBefore.round && cur().modelFor('B').startedAtMs === bBefore.startedAtMs)
  cur().hydrateLogPage({ logs: [{ key: 'L1', content: 'x', log_type: 'other', status: 'ok' }] }, 'A')
  check('hook/hydrateLogPage 打到非当前 sid 落在那个 sid', cur().modelFor('A').dbLogs.length === 1)
  check('hook/hydrateLogPage 不动 feed', cur().modelFor('A').feed.length === 3)
  inst.unmount()
}

// ③ hook：进程级通道兜底（通道开、sid 未订阅过）。
function testHookGlobalFallback(__renderHook, useRunModels, setGlobalOn) {
  // ---- 进程级通道打开：还没订阅过的 sid，第一次事件也不能丢 ----
  setGlobalOn(true)
  const inst2 = __renderHook((p) => useRunModels(p.sid), { sid: 'A' })
  globalThis.window.onCppEvent(toolEv('Z', 'exec'))
  check('hook/进程级通道兜底：没订阅过的 sid 的事件也进模型',
    inst2.result.modelFor('Z').feed.length === 1 && inst2.result.modelFor('Z').feed[0].name === 'exec')
  check('hook/进程级通道兜底不影响已知 sid 的模型',
    inst2.result.modelFor('A').feed.length === 0)
  inst2.unmount()
}

// ④ 源码层防复活：关键写法不许被改回去。
function testSourceGuard() {
  const srcHook = fs.readFileSync(path.join(webuiRoot, 'src/lib/useRunModels.js'), 'utf8')
  const srcModel = fs.readFileSync(path.join(webuiRoot, 'src/lib/runmodel.js'), 'utf8')
  const srcRuntime = fs.readFileSync(path.join(webuiRoot, 'src/app/useAppRuntime.js'), 'utf8')
  const srcApp = fs.readFileSync(path.join(webuiRoot, 'src/App.jsx'), 'utf8')
  check('源码/每个 sid 都订阅 onChatEvent', /onChatEvent\(sid,/.test(srcHook))
  check('源码/订阅依赖是稳定 sid key（事件到来不重订阅）',
    /Object\.keys\(models\.bySid\)\.sort\(\)\.join\('/.test(srcHook))
  check('源码/只 ensure 不 reset', /type: 'ensure'/.test(srcHook) && !/type: 'reset'/.test(srcHook))
  check('源码/计时器按「任一 sid 在跑」推进', /some\(\(m\) => m && m\.active\)/.test(srcHook))
  check('源码/runmodel 既有导出都还在', ['initialRunModel', 'runReducer', 'elapsedMs', 'logRows', 'logTreeOf', 'levelFromLogText']
    .every((n) => new RegExp(`export function ${n}\\b`).test(srcModel)))
  check('源码/runmodel 有 per-sid 层', /export function initialRunModels\(\)/.test(srcModel)
    && /export function modelsReducer\(/.test(srcModel))
  check('源码/useAppRuntime 用 useRunModels 且透出 modelFor',
    /useRunModels\(state\.activeSessionId\)/.test(srcRuntime) && /\bmodelFor,/.test(srcRuntime))
  check('源码/App.jsx 仍只认 model（零改动）', !/useRunModel/.test(srcApp) && /model\.feed/.test(srcApp))
}

async function main() {
  const server = await createServer({
    root: webuiRoot,
    configFile: path.join(webuiRoot, 'vite.config.js'),
    // 'react' 指向本目录的最小 hooks 运行时（e2e/hooks_runtime.mjs）——
    //   Node 里没有 DOM，跑不了真实 React 的 effect，而 useRunModels 的关键行为全在 effect 里。
    resolve: {
      alias: [
        { find: /^react$/, replacement: path.join(webuiRoot, 'e2e/hooks_runtime.mjs') },
        // hook 的 bridge 换成替身：进程级通道可开关 ⇒ 能单独验「per-sid 订阅覆盖了每个已知 sid」。
        { find: /^\.\/bridge$/, replacement: path.join(webuiRoot, 'e2e/bridge_switchable.mjs') },
      ],
    },
    // 只用 ssrLoadModule，不需要浏览器端的依赖预打包（关掉扫描，免得关服时报一堆扫描错）。
    optimizeDeps: { noDiscovery: true },
    // 独立 cacheDir：本测试的 config 与其它 e2e 不同（alias）⇒ 共用缓存会互相触发「重新预打包」。
    cacheDir: path.join(webuiRoot, 'node_modules/.vite-e2e-multisession'),
    server: { host: '127.0.0.1', port: 0, strictPort: false, probePort: false },
  })
  await server.listen()
  const addr = server.httpServer.address()
  const port = typeof addr === 'object' && addr ? addr.port : server.config.server.port
  console.log(`vite dev @ http://127.0.0.1:${port}`)

  try {
    globalThis.window = makeWindow()
    const rm = await server.ssrLoadModule('/src/lib/runmodel.js')
    let st = testReducerInit(rm)
    st = testReducerSwitch(rm, st)
    st = testReducerHydrate(rm, st)
    await testBridgeRouting(server, rm)
    await testHookRuntime(server)
    testSourceGuard()
  } finally {
    await server.close()
    delete globalThis.window
  }

  console.log(`\n${pass} passed, ${fail} failed`)
  if (fail) {
    for (const f of failures) console.log('  FAILED: ' + f)
    process.exit(1)
  }
}

main().catch((e) => {
  console.error(e)
  process.exit(1)
})

// 起因（用户 2026-10-24 报障）：「多个正在对话可以相互切换正常正确」——
//   旧实现是**单会话单例**：useRunModel 在 sid 变化时整体 reset ⇒ A 正在跑时切到 B，
//   A 的工具卡 / 轮号 / 计时全丢；切回 A 只能靠 DB 对账补一部分。
//
//   ⑤ hook 对外契约：model = 当前 sid 的模型、modelFor(未知 sid) 给空模型（不是 undefined）。
//
// 用法（在 webui/ 下）：node e2e/multi_session_run.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
