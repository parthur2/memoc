// session_restore.test.mjs —— 「切回会话的对账 + 补齐」契约测试（2026-10-24）
//
// 本文件锁六件事：
import { createServer } from 'vite'
import fs from 'fs'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')
const repoRoot = path.resolve(webuiRoot, '..')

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

// 消息工厂（对齐 lib/appMessages.js 的 shape：dbId=0 = 本地实时消息）。
const um = (content, dbId = 0) => ({ id: Math.random(), dbId, role: 'user', content, rounds: [] })
const am = (content, dbId = 0) => ({ id: Math.random(), dbId, role: 'assistant', content, rounds: [] })

// 场景共用的消息样本：库里最终稿 + 本地半截正文。
const full = [
  { dbId: 10, role: 'user', content: '问题', rounds: [] },
  { dbId: 11, role: 'assistant', content: '回答前半和后半', rounds: [{ round: 1, text: '回答前半和后半' }] },
]
const half = [um('问题'), am('回答前半')]
const tree = { rounds: [{ round_id: 3, ts_ms: 1700000000000 }, { round_id: 5, ts_ms: 1700000500000 }] }

// 起 vite dev server（随机端口），返回 server 实例。
async function startViteServer() {
  const server = await createServer({
    root: webuiRoot,
    configFile: path.join(webuiRoot, 'vite.config.js'),
    server: { host: '127.0.0.1', port: 0, strictPort: false, probePort: false },
  })
  await server.listen()
  const addr = server.httpServer.address()
  const port = typeof addr === 'object' && addr ? addr.port : server.config.server.port
  console.log(`vite dev @ http://127.0.0.1:${port}`)
  return server
}

//   ① 库里最终稿能补上本地半截正文（finish 丢失场景）；
// 场景①：库里最终稿补上本地半截正文（完成事件丢失场景）。
function testMergeFinalDraft(restore) {
  const { mergeSessionMessages } = restore
  // ---- ① 库里最终稿补上本地半截正文（完成事件丢失场景）----
  const half = [um('问题'), am('回答前半')]
  const full = [
    { dbId: 10, role: 'user', content: '问题', rounds: [] },
    { dbId: 11, role: 'assistant', content: '回答前半和后半', rounds: [{ round: 1, text: '回答前半和后半' }] },
  ]
  const merged = mergeSessionMessages(half, full)
  check('合并/库里最终稿补上本地半截正文', merged.length === 2 && merged[1].content === '回答前半和后半',
    JSON.stringify(merged.map((m) => m.content)))
  check('合并/补齐后拿到库的 dbId', merged[1].dbId === 11, 'dbId=' + merged[1].dbId)
  check('合并/轮块取库里版本', (merged[1].rounds || []).length === 1)
}

//   ② 本地未落库的消息不被吞、也不与库里重复（同样的问题问两次）；
// 场景②：本地未落库的消息不被吞、也不与库里重复（同样的问题问两次）。
function testMergeDedup(restore) {
  const { mergeSessionMessages } = restore
  // ---- ② 本地未落库的消息不被吞、也不与库里重复 ----
  const one = mergeSessionMessages([um('问题'), am('回答')], full)
  check('合并/本地消息被认领到库里行（不重复）', one.length === 2, 'len=' + one.length)
  check('合并/认领后 dbId 回填', one[0].dbId === 10 && one[1].dbId === 11)

  const twice = mergeSessionMessages(
    [um('问题'), am('回答'), um('问题'), am('回答2')],
    [
      { dbId: 10, role: 'user', content: '问题', rounds: [] },
      { dbId: 11, role: 'assistant', content: '回答', rounds: [] },
      { dbId: 12, role: 'user', content: '问题', rounds: [] },
      { dbId: 13, role: 'assistant', content: '回答2', rounds: [] },
    ],
  )
  check('合并/同样的问题问两次也不重复', twice.length === 4, 'len=' + twice.length)
}

//   ③ 本地缺的尾部消息按库里补齐；
// 场景③：本地缺的尾部消息按库里补齐；断链提示气泡以库里为准。
function testMergeTailAndBroken(restore) {
  const { mergeSessionMessages } = restore
  // ---- ③ 本地缺的尾部消息按库里补齐 ----
  const tail = mergeSessionMessages(
    [{ dbId: 10, role: 'user', content: '问题', rounds: [] }],
    full,
  )
  check('合并/本地缺的尾部消息补齐', tail.length === 2 && tail[1].content === '回答前半和后半',
    'len=' + tail.length)

  // ---- 断链场景：界面留的是「事件通道无响应」提示气泡，库里是真正答案 ⇒ 以库里为准 ----
  const broken = mergeSessionMessages(
    [um('问题'), am('事件通道无响应，请重试或刷新')],
    [
      { dbId: 10, role: 'user', content: '问题', rounds: [] },
      { dbId: 11, role: 'assistant', content: '真正的最终答案', rounds: [{ round: 1, text: '真正的最终答案' }] },
    ],
  )
  check('合并/断链提示气泡被库里最终稿替换', broken.length === 2 && broken[1].content === '真正的最终答案',
    JSON.stringify(broken.map((m) => m.content)))
}

// 场景④：同一 messagelist 行展开成 user/assistant 两条（后端同 id）⇒ 合并不能串内容。
function testMergeSharedId(restore) {
  const { mergeSessionMessages } = restore
  // ---- ④ 同一 messagelist 行展开成 user/assistant 两条（后端同 id）⇒ 合并不能串内容 ----
  //    后端 load_session_history 把一行 messagelist 展开成 user / assistant 两条，**id 相同**
  //    （session_store.cpp::loadPage 的 m.id = r.message_row_id）⇒ 只按 id 建表会把 user 行
  //    覆盖成 assistant 行 ⇒ 用户那条消息被换成助手正文（真机闸门 verify_round_cards.py 抓到过）。
  const shared = mergeSessionMessages(
    [um('多轮工具卡回归测试', 10), am('第一轮正文：先执行一条命令。', 10)],
    [
      { dbId: 10, role: 'user', content: '多轮工具卡回归测试', rounds: [] },
      { dbId: 10, role: 'assistant', content: '第一轮正文：先执行一条命令。', rounds: [{ round: 1, text: '第一轮正文：先执行一条命令。' }] },
    ],
  )
  check('合并/同行 id 的 user 与 assistant 不串内容',
    shared[0].content === '多轮工具卡回归测试' && shared[1].content === '第一轮正文：先执行一条命令。',
    JSON.stringify(shared.map((m) => m.content)))
  check('合并/同行 id 时 user 与 assistant 角色不被互换',
    shared[0].role === 'user' && shared[1].role === 'assistant')
}

//   ④ 后端说「在跑」⇒ 恢复运行态（轮号 + 计时起点来自层级树）；
// 场景⑤a：后端说「在跑」⇒ 恢复运行态。
function testRestoreRunning(restore) {
  const { planSessionRestore } = restore
  // ---- ⑤ 后端说在跑 ⇒ 恢复运行态 ----
  const runPlan = planSessionRestore({ status: 'running', typing: false, localMessages: [], dbMessages: [], tree })
  check('对账/在跑时 typing 置真', runPlan.typing === true)
  check('对账/在跑时轮号取最后轮', runPlan.run && runPlan.run.round === 5, JSON.stringify(runPlan.run))
  check('对账/在跑时计时起点取该轮开始时刻', runPlan.run && runPlan.run.startedAtMs === 1700000500000)
  check('对账/在跑时 active=true', runPlan.run && runPlan.run.active === true)
  // 🔴 在跑时**不看库里是否更全**（gained）：后端 chat_status 是「有没有 run 在飞」的真源。
  //    F5 刷新后「中断本轮」常驻的根因之一：这里被 gained 误杀成 typing=false，而事件又补发不来。
  const runningGainedPlan = planSessionRestore({
    status: 'running', typing: false, localMessages: half, dbMessages: full, tree,
  })
  check('对账/在跑时即便库里正文更全也保持 typing=true（不被 gained 误杀）',
    runningGainedPlan.typing === true, 'typing=' + runningGainedPlan.typing)
  const cancellingPlan = planSessionRestore({
    status: 'cancelling', typing: false, localMessages: [], dbMessages: [], tree,
  })
  check('对账/取消中 typing 也置真', cancellingPlan.typing === true, 'typing=' + cancellingPlan.typing)
}

//   ⑤ 后端说「已结束」且库里正文更全 ⇒ 收掉本地假的「运行中」；库里没更新 ⇒ 不动（不误杀刚启动的轮）；
// 场景⑤b：后端说「已结束」且库里正文更全 ⇒ 收掉本地假的「运行中」；库里没更新 ⇒ 不动。
function testRestoreFinished(restore) {
  const { planSessionRestore } = restore
  // ---- ⑤ 后端说已结束：库里更全 ⇒ 收掉假的运行中；库里没更新 ⇒ 不动 ----
  const donePlan = planSessionRestore({ status: 'idle', typing: true, localMessages: half, dbMessages: full, tree: {} })
  check('对账/已结束且库里正文更全 ⇒ 收掉运行中', donePlan.typing === false, 'typing=' + donePlan.typing)
  check('对账/已结束且库里正文更全 ⇒ 判定该轮已落库', donePlan.finished === true)
  check('对账/已结束且库里正文更全 ⇒ 给出合并后的消息', !!donePlan.messages)
  check('对账/已结束时不改运行态起点（计时器不一直涨）',
    !donePlan.run || donePlan.run.startedAtMs === 0, JSON.stringify(donePlan.run))

  const freshPlan = planSessionRestore({
    status: 'idle', typing: true, localMessages: [um('刚开始的问题')], dbMessages: [], tree: {},
  })
  check('对账/库里没更新 ⇒ 不动 typing（不误杀刚启动的轮）', freshPlan.typing === true, 'typing=' + freshPlan.typing)
  check('对账/库里没更新 ⇒ 不改消息', freshPlan.messages === null)
}

// 场景⑤c：不在跑时不带计时起点，但轮号仍取最后轮。
function testRunStateIdle(restore) {
  const { runStateFromTree } = restore
  const idleState = runStateFromTree(tree, 'idle')
  check('运行态/不在跑时不带计时起点', idleState.startedAtMs === 0 && idleState.active === false)
  check('运行态/轮号仍取最后轮（徽标不显示 r0）', idleState.round === 5)
}

//   ⑥ reducer 两条新动作（mergeMessages / restoreRun）+ 源码层防复活。
// 场景⑥：reducer 的两条新动作（mergeMessages / restoreRun）。
async function testReducerActions(server) {
  // ---- ⑥ reducer 的两条新动作 ----
  const sessionsMod = await server.ssrLoadModule('/src/lib/sessions.js')
  const base = {
    sessions: { s1: { id: 's1', title: '', messages: [am('旧')], typing: false } },
    order: ['s1'],
    activeSessionId: 's1',
  }
  const mergedState = sessionsMod.sessionReducer(base, {
    type: 'mergeMessages', sid: 's1', messages: [am('新')],
  })
  check('sessions/mergeMessages 覆盖会话消息',
    mergedState.sessions.s1.messages.length === 1 && mergedState.sessions.s1.messages[0].content === '新')
  check('sessions/mergeMessages 不动其它会话', mergedState.sessions.s1.title === base.sessions.s1.title)

  const runmod = await server.ssrLoadModule('/src/lib/runmodel.js')
  let rs = runmod.runReducer(runmod.initialRunModel('s1'), { type: 'reset', sid: 's1' })
  rs = runmod.runReducer(rs, { type: 'restoreRun', sid: 's1', run: { round: 5, startedAtMs: 1000, active: true } })
  check('runmodel/restoreRun 恢复轮号', rs.round === 5, 'round=' + rs.round)
  check('runmodel/restoreRun 恢复计时起点', rs.startedAtMs === 1000)
  check('runmodel/restoreRun 恢复运行标志', rs.active === true)
  const other = runmod.runReducer(rs, { type: 'restoreRun', sid: 's2', run: { round: 9, startedAtMs: 9, active: true } })
  check('runmodel/restoreRun 别的 sid 不污染当前模型', other.round === 5 && other.active === true)
}

// 源码层防复活：这些形态不许再退化回旧写法。
function testSourceGuards() {
  // ---- 源码层防复活 ----
  const actions = fs.readFileSync(path.join(webuiRoot, 'src/app/useAppActions.js'), 'utf8')
  const sess = fs.readFileSync(path.join(webuiRoot, 'src/lib/sessions.js'), 'utf8')
  const rmod = fs.readFileSync(path.join(webuiRoot, 'src/lib/runmodel.js'), 'utf8')
  check('源码/切回走对账 reconcileSession', /async function reconcileSession/.test(actions))
  check('源码/对账查后端状态 chat_status', /bridgeChatStatus\(cid\)/.test(actions))
  check('源码/对账拉库里最新一页', /loadSessionHistory\(\{/.test(actions))
  check('源码/对账结果合进会话 store', /type: 'mergeMessages'/.test(actions))
  check('源码/对账结果恢复运行态', /restoreRun\(plan\.run, cid\)/.test(actions))
  check('源码/sessions 有 mergeMessages 动作', /case 'mergeMessages'/.test(sess))
  check('源码/runmodel 有 restoreRun 动作', /case 'restoreRun'|action\.type === 'restoreRun'/.test(rmod))
}

async function main() {
  const server = await startViteServer()
  try {
    const restore = await server.ssrLoadModule('/src/lib/sessionRestore.js')
    testMergeFinalDraft(restore)
    testMergeDedup(restore)
    testMergeTailAndBroken(restore)
    testMergeSharedId(restore)
    testRestoreRunning(restore)
    testRestoreFinished(restore)
    testRunStateIdle(restore)
    await testReducerActions(server)
    testSourceGuards()
  } finally {
    await server.close()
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
// 起因（用户追问）：「切换对话后，如何确保恢复对话内容？断开会话后实际并没有合理的恢复机制。」
//   切回链路原本只有「不清空 + 从库补工具行」，没有对账 ⇒ ① 运行态（轮号/计时）归零；
//   ② 上一轮已跑完但完成事件丢失时，界面永远停在「运行中 + 半截正文」（库里其实已落库完整内容）。
//
// 用法（在 webui/ 下）：node e2e/session_restore.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
