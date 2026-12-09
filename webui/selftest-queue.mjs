// selftest-queue.mjs —— 会话级用户消息队列前端自检（桥命令 / 队列定位 / 队列面板渲染 / 插入信息渲染）。
// 跑法（webui 目录）：esbuild selftest-queue.mjs --bundle --platform=node --format=esm --jsx=automatic --packages=external --outfile=tmp/queue_selftest.bundle.mjs && node tmp/queue_selftest.bundle.mjs
// 覆盖：7 条 queue_* 命令名与 snake_case 载荷 / 载荷类型归一 / 返回归一 / 错误传播 / resolveQueueTarget 定位 / MessageQueuePanel 渲染 / 插入信息渲染层。

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

// 🔴 bridge_core 在模块顶层就装 window.onCppResult ⇒ 必须先塞最小 window 桩再 import。
globalThis.window = {
  addEventListener() {}, removeEventListener() {},
  onCppEvent: null, onCppResult: null,
}

const {
  queueAdd, queueList, queueUpdate, queueDelete, queueSetFlag, queueTake, queuePump,
  QUEUE_FLAG_NORMAL, QUEUE_FLAG_INSERT,
} = await import('./src/lib/bridge.js')
const { resolveQueueTarget } = await import('./src/app/useAppQueue.js')
const { DRAFT_SID } = await import('./src/app/appConsts.js')
const { createElement } = await import('react')
const { renderToStaticMarkup } = await import('react-dom/server')
const { default: MessageQueuePanel } = await import('./src/components/zone/col/MessageQueuePanel.jsx')

let passed = 0
let failed = 0

function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) {
    passed++
    console.log(`PASS  ${name}`)
  } else {
    failed++
    console.log(`FAIL  ${name}  => 实际 ${a} / 期望 ${e}`)
  }
}

// 装桥桩：记录 cmd / 载荷，按 responder 给回包（异步回，走真实的 window.onCppResult 通道）。
// 🔴 每次调用都换一副新桩并在 finally 里拆掉 ⇒ 断言之间不会互相污染。
async function withBridge(responder, fn) {
  const calls = []
  globalThis.window.cppBridge = (cmd, a, b, c, sid) => {
    let payload = null
    try { payload = JSON.parse(a) } catch (_) { payload = { __raw: a } }
    calls.push({ cmd, payload, sid })
    const res = responder ? responder(cmd, payload) : { ok: true }
    setTimeout(() => {
      if (typeof window.onCppResult === 'function') {
        window.onCppResult(Object.assign({}, res, { sessionId: sid, reqId: c }))
      }
    }, 0)
  }
  try {
    return await fn(calls)
  } finally {
    delete globalThis.window.cppBridge
  }
}

// 断言一次调用确实 reject 了，且错误信息含指定片段（后端 msg 不许被吞）。
async function checkRejects(name, fn, needle) {
  let msg = null
  try { await fn() } catch (e) { msg = String((e && e.message) || e) }
  check(`${name}: reject`, msg !== null, true)
  check(`${name}: 错误信息含「${needle}」`, msg !== null && msg.indexOf(needle) >= 0, true)
}

console.log('=== 1 六条桥命令：命令名 + snake_case 载荷 ===')
await withBridge(null, async (calls) => {
  await queueAdd({ projectId: 7, conversationId: 'sid-1', mid: 12, msgtype: 1, message: '第一条' })
  check('queue_add 命令名', calls[0].cmd, 'queue_add')
  check('queue_add 载荷键名', Object.keys(calls[0].payload).sort(),
    ['conversation_id', 'message', 'mid', 'msgtype', 'project_id'])
  check('queue_add 载荷值', calls[0].payload,
    { project_id: 7, conversation_id: 'sid-1', mid: 12, msgtype: 1, message: '第一条' })
  check('queue_add 第 5 参 = __global__ 哨兵', calls[0].sid, '__global__')
})
await withBridge(null, async (calls) => {
  await queueList({ projectId: 7, conversationId: 'sid-1' })
  check('queue_list 命令名', calls[0].cmd, 'queue_list')
  check('queue_list 载荷键名', Object.keys(calls[0].payload).sort(), ['conversation_id', 'project_id'])
})
await withBridge(null, async (calls) => {
  await queueUpdate({ projectId: 7, conversationId: 'sid-1', id: 11, message: '改过的' })
  check('queue_update 命令名', calls[0].cmd, 'queue_update')
  check('queue_update 载荷键名', Object.keys(calls[0].payload).sort(),
    ['conversation_id', 'id', 'message', 'project_id'])
})
await withBridge(null, async (calls) => {
  await queueDelete({ projectId: 7, conversationId: 'sid-1', id: 11 })
  check('queue_delete 命令名', calls[0].cmd, 'queue_delete')
  check('queue_delete 载荷键名', Object.keys(calls[0].payload).sort(),
    ['conversation_id', 'id', 'project_id'])
})
await withBridge(null, async (calls) => {
  await queueSetFlag({ projectId: 7, conversationId: 'sid-1', id: 11, msgflag: 1 })
  check('queue_set_flag 命令名', calls[0].cmd, 'queue_set_flag')
  check('queue_set_flag 载荷键名', Object.keys(calls[0].payload).sort(),
    ['conversation_id', 'id', 'msgflag', 'project_id'])
})
await withBridge(null, async (calls) => {
  await queueTake({ projectId: 7, conversationId: 'sid-1' })
  check('queue_take 命令名', calls[0].cmd, 'queue_take')
  check('queue_take 载荷键名', Object.keys(calls[0].payload).sort(), ['conversation_id', 'project_id'])
})
await withBridge(null, async (calls) => {
  await queuePump({ projectId: 7, conversationId: 'sid-1' })
  check('queue_pump 命令名', calls[0].cmd, 'queue_pump')
  check('queue_pump 载荷键名', Object.keys(calls[0].payload).sort(),
    ['conversation_id', 'priority_id', 'project_id'])
})
await withBridge(null, async (calls) => {
  await queuePump({ projectId: 7, conversationId: 'sid-1', priorityId: 12 })
  check('queue_pump 带优先级（停止&插入）', calls[0].payload.priority_id, 12)
})
check('msgflag 常量：普通 / 插入', [QUEUE_FLAG_NORMAL, QUEUE_FLAG_INSERT], [0, 1])

console.log('=== 2 载荷类型归一 ===')
await withBridge(null, async (calls) => {
  await queueAdd({ projectId: 7, conversationId: 'sid-1', mid: '12', message: 42 })
  check('mid 字符串 => 数字', calls[0].payload.mid, 12)
  check('message 数字 => 字符串', calls[0].payload.message, '42')
  check('msgtype 缺省 => 1', calls[0].payload.msgtype, 1)
})
await withBridge(null, async (calls) => {
  await queueAdd({ projectId: 7, conversationId: 'sid-1', mid: 'abc', message: null })
  check('mid 脏值 => 0', calls[0].payload.mid, 0)
  check('message null => 空串', calls[0].payload.message, '')
})
await withBridge(null, async (calls) => {
  await queueAdd({ projectId: 7, conversationId: 'sid-1', message: undefined })
  check('mid 未传 => 0', calls[0].payload.mid, 0)
  check('message 未传 => 空串', calls[0].payload.message, '')
})
await withBridge(null, async (calls) => {
  await queueSetFlag({ projectId: 7, conversationId: 'sid-1', id: 11, msgflag: '1' })
  check('msgflag 字符串 => 数字', calls[0].payload.msgflag, 1)
})
await withBridge(null, async (calls) => {
  await queueSetFlag({ projectId: 7, conversationId: 'sid-1', id: 11, msgflag: 'x' })
  check('msgflag 脏值 => 0', calls[0].payload.msgflag, 0)
})
await withBridge(null, async (calls) => {
  await queueSetFlag({ projectId: 7, conversationId: 'sid-1', id: 11, msgflag: 0 })
  check('msgflag 0 不被兜底改写', calls[0].payload.msgflag, 0)
})
await withBridge(null, async (calls) => {
  await queueUpdate({ projectId: 7, conversationId: 'sid-1', id: 'abc-1', message: 'x' })
  check('id 原样透传（不转数字）', calls[0].payload.id, 'abc-1')
})
await withBridge(null, async (calls) => {
  await queueDelete({ projectId: 7, conversationId: 'sid-1', id: 0 })
  check('delete 的 id 原样透传', calls[0].payload.id, 0)
})

console.log('=== 3 返回归一 ===')
await withBridge(() => ({ ok: true }), async () => {
  const res = await queueList({ projectId: 7, conversationId: 'sid-1' })
  check('queue_list 缺 rows => 空数组', res.rows, [])
  check('queue_list 结果含 rows + lastFailed 两个键', Object.keys(res).sort(), ['lastFailed', 'rows'])
  check('queue_list 缺 last_failed => false（不拦发送）', res.lastFailed, false)
})
await withBridge(() => ({ ok: true, rows: 'not-array', last_failed: true }), async () => {
  const res = await queueList({ projectId: 7, conversationId: 'sid-1' })
  check('queue_list rows 非数组 => 空数组', res.rows, [])
  check('queue_list last_failed => lastFailed=true（上次失败 ⇒ 新消息直接发送）', res.lastFailed, true)
})
await withBridge(() => ({ ok: true, rows: [{ id: 11, message: 'x', msgflag: 0 }] }), async () => {
  const res = await queueList({ projectId: 7, conversationId: 'sid-1' })
  check('queue_list rows 数组原样透传', res.rows, [{ id: 11, message: 'x', msgflag: 0 }])
})
await withBridge(() => ({ ok: true }), async () => {
  const res = await queueTake({ projectId: 7, conversationId: 'sid-1' })
  check('queue_take 空回包归一', res, { ids: [], message: '', mid: 0, msgtype: 1, inserts: '' })
})
await withBridge(() => ({ ok: true, ids: 'x', message: 123, mid: '5', msgtype: '2', inserts: 9 }), async () => {
  const res = await queueTake({ projectId: 7, conversationId: 'sid-1' })
  check('queue_take 脏字段归一', res, { ids: [], message: '', mid: 5, msgtype: 2, inserts: '' })
})
await withBridge(() => ({ ok: true, ids: [3, 5], message: '队首', mid: 7, msgtype: 1, inserts: 'a\nb' }), async () => {
  const res = await queueTake({ projectId: 7, conversationId: 'sid-1' })
  check('queue_take 正常回包透传', res, { ids: [3, 5], message: '队首', mid: 7, msgtype: 1, inserts: 'a\nb' })
})
await withBridge(() => ({ ok: true }), async () => {
  const res = await queuePump({ projectId: 7, conversationId: 'sid-1' })
  check('queue_pump 空回包归一', res, { started: false, running: false })
})
await withBridge(() => ({ ok: true, started: true, running: true }), async () => {
  const res = await queuePump({ projectId: 7, conversationId: 'sid-1' })
  check('queue_pump 正常回包透传', res, { started: true, running: true })
})
await withBridge(() => ({ ok: true, started: 'yes', running: 1 }), async () => {
  const res = await queuePump({ projectId: 7, conversationId: 'sid-1' })
  check('queue_pump 脏字段归一为布尔', res, { started: true, running: true })
})

console.log('=== 4 错误传播 ===')
await withBridge(() => ({ ok: false, msg: '该 conversation_id 在本项目下不存在' }), async () => {
  await checkRejects('queue_add 业务失败', () => queueAdd({ projectId: 7, conversationId: 'x', mid: 1, message: 'm' }),
    '该 conversation_id 在本项目下不存在')
})
await withBridge(() => ({ ok: false, msg: 'queue_list 失败' }), async () => {
  await checkRejects('queue_list 业务失败', () => queueList({ projectId: 7, conversationId: 'x' }), 'queue_list 失败')
})
await withBridge(() => ({ ok: false, msg: 'boom-update' }), async () => {
  await checkRejects('queue_update 业务失败', () => queueUpdate({ projectId: 7, conversationId: 'x', id: 1, message: 'm' }), 'boom-update')
})
await withBridge(() => ({ ok: false, msg: 'boom-delete' }), async () => {
  await checkRejects('queue_delete 业务失败', () => queueDelete({ projectId: 7, conversationId: 'x', id: 1 }), 'boom-delete')
})
await withBridge(() => ({ ok: false, msg: 'boom-flag' }), async () => {
  await checkRejects('queue_set_flag 业务失败', () => queueSetFlag({ projectId: 7, conversationId: 'x', id: 1, msgflag: 1 }), 'boom-flag')
})
await withBridge(() => ({ ok: false, msg: 'boom-take' }), async () => {
  await checkRejects('queue_take 业务失败', () => queueTake({ projectId: 7, conversationId: 'x' }), 'boom-take')
})
await withBridge(() => ({ ok: false, msg: 'boom-pump' }), async () => {
  await checkRejects('queue_pump 业务失败', () => queuePump({ projectId: 7, conversationId: 'x' }), 'boom-pump')
})
await withBridge(() => ({ ok: false }), async () => {
  await checkRejects('queue_add 失败无 msg 用命令名兜底',
    () => queueAdd({ projectId: 7, conversationId: 'x', mid: 1, message: 'm' }), 'queue_add 失败')
})
delete globalThis.window.cppBridge
await checkRejects('queue_add 桥不可用', () => queueAdd({ projectId: 7, conversationId: 'x', mid: 1, message: 'm' }), 'cppBridge 不可用')
await checkRejects('queue_list 桥不可用', () => queueList({ projectId: 7, conversationId: 'x' }), 'cppBridge 不可用')
await checkRejects('queue_update 桥不可用', () => queueUpdate({ projectId: 7, conversationId: 'x', id: 1, message: 'm' }), 'cppBridge 不可用')
await checkRejects('queue_delete 桥不可用', () => queueDelete({ projectId: 7, conversationId: 'x', id: 1 }), 'cppBridge 不可用')
await checkRejects('queue_set_flag 桥不可用', () => queueSetFlag({ projectId: 7, conversationId: 'x', id: 1, msgflag: 1 }), 'cppBridge 不可用')
await checkRejects('queue_take 桥不可用', () => queueTake({ projectId: 7, conversationId: 'x' }), 'cppBridge 不可用')
await checkRejects('queue_pump 桥不可用', () => queuePump({ projectId: 7, conversationId: 'x' }), 'cppBridge 不可用')

console.log('=== 5 队列定位（resolveQueueTarget）===')
check('DRAFT_SID 字面量', DRAFT_SID, '__draft__')

// 造 stateRef / focusRef（只要 .current 形状对即可）。
function refs(sessions, focusProjectId) {
  return {
    stateRef: { current: { sessions } },
    focusRef: { current: { projectId: focusProjectId } },
  }
}

check('空 sid => null', resolveQueueTarget('', refs({}, 3)), null)
check('undefined sid => null', resolveQueueTarget(undefined, refs({}, 3)), null)
check('null sid => null', resolveQueueTarget(null, refs({}, 3)), null)
check('草稿 sid => null（无处可排队）', resolveQueueTarget(DRAFT_SID, refs({}, 3)), null)
check('会话有 project_id => 用它', resolveQueueTarget('sid-1', refs({ 'sid-1': { project_id: 7 } }, 3)),
  { projectId: 7, conversationId: 'sid-1' })
check('会话没有 project_id => 回落 focus', resolveQueueTarget('sid-1', refs({ 'sid-1': {} }, 3)),
  { projectId: 3, conversationId: 'sid-1' })
check('两者都没有 => 回落 0', resolveQueueTarget('sid-1', refs({ 'sid-1': {} }, undefined)),
  { projectId: 0, conversationId: 'sid-1' })
check('会话不在 sessions 表 => 回落 focus', resolveQueueTarget('sid-x', refs({ 'sid-1': {} }, 3)),
  { projectId: 3, conversationId: 'sid-x' })
check('project_id 字符串 => 数字', resolveQueueTarget('sid-1', refs({ 'sid-1': { project_id: '5' } }, 3)),
  { projectId: 5, conversationId: 'sid-1' })
check('project_id 为 null => 回落 focus', resolveQueueTarget('sid-1', refs({ 'sid-1': { project_id: null } }, 3)),
  { projectId: 3, conversationId: 'sid-1' })
check('project_id 为 0 => 不回落 focus', resolveQueueTarget('sid-1', refs({ 'sid-1': { project_id: 0 } }, 3)),
  { projectId: 0, conversationId: 'sid-1' })
check('返回键名（camelCase，摊进桥载荷时再转 snake_case）',
  Object.keys(resolveQueueTarget('sid-1', refs({ 'sid-1': { project_id: 7 } }, 3))),
  ['projectId', 'conversationId'])

console.log('=== 5b 生产形状的会话行必须带 project_id ===')
// 🔴 回归点：上面「会话有 project_id ⇒ 用它」这条分支，此前**生产代码永远走不到**
//    （sessions[sid].project_id 恒 undefined）⇒ 断言全在手搓对象上 ⇒ 假绿。
//    现在用真工厂 makeSession + 真 reducer 造会话行，钉住「按会话自己的项目找库」。
const { makeSession, sessionReducer, initialSessionState } = await import('./src/lib/sessions.js')
const prodSession = makeSession({ id: 'sid-p', title: '生产形状', projectId: 7 })
check('makeSession 带出 project_id', prodSession.project_id, 7)
check('生产形状会话 => resolveQueueTarget 用它（不回落 focus）',
  resolveQueueTarget('sid-p', refs({ 'sid-p': prodSession }, 3)),
  { projectId: 7, conversationId: 'sid-p' })
const created = sessionReducer(initialSessionState,
  { type: 'create', session: makeSession({ id: 'sid-q', title: '后补' }) })
check('刚建的会话还没有 project_id', created.sessions['sid-q'].project_id, null)
const projected = sessionReducer(created,
  { type: 'setSessionProject', sid: 'sid-q', projectId: 9 })
check('setSessionProject 补上 project_id', projected.sessions['sid-q'].project_id, 9)
check('补过 project_id 的会话 => resolveQueueTarget 用它（不回落 focus）',
  resolveQueueTarget('sid-q', refs({ 'sid-q': projected.sessions['sid-q'] }, 3)),
  { projectId: 9, conversationId: 'sid-q' })

console.log('=== 6 队列面板渲染（MessageQueuePanel）===')
check('空队列 => 不渲染（不占位）', renderToStaticMarkup(createElement(MessageQueuePanel, { rows: [] })), '')
check('未传 rows => 不渲染', renderToStaticMarkup(createElement(MessageQueuePanel, {})), '')

const ROWS = [
  { id: 11, mid: 3, msgtype: 1, msgflag: 0, message: '第一条待发' },
  { id: 12, mid: 3, msgtype: 1, msgflag: 1, message: '第二条待发' },
]
const html = renderToStaticMarkup(createElement(MessageQueuePanel, {
  rows: ROWS, editId: 12,
  onEdit() {}, onInsert() {}, onStopInsert() {}, onDelete() {},
}))
check('标题带条数', html.includes('待发队列（2）'), true)
check('第一条文本在', html.includes('第一条待发'), true)
check('第二条文本在', html.includes('第二条待发'), true)
check('序号 1', /class="mqueue-no">1</.test(html), true)
check('序号 2', /class="mqueue-no">2</.test(html), true)
check('按钮数 = 2 项 × 4 个动作', (html.match(/<button/g) || []).length, 8)
check('编辑按钮', html.includes('>编辑<'), true)
check('插入按钮', html.includes('>插入<'), true)
check('停止&插入按钮（HTML 转义成 &amp;）', html.includes('>停止&amp;插入<'), true)
check('删除按钮', html.includes('>删除<'), true)
check('插入徽标只有 1 个（msgflag=1 那条）', (html.match(/class="mqueue-badge"/g) || []).length, 1)
check('编辑中徽标只有 1 个（editId 命中那条）', (html.match(/class="mqueue-badge edit"/g) || []).length, 1)
check('插入徽标文本', html.includes('>插入</span>'), true)
check('编辑中徽标文本', html.includes('>编辑中</span>'), true)
check('短文本不截断', html.includes('>第一条待发</span>'), true)

const longText = '长'.repeat(130)
const longHtml = renderToStaticMarkup(createElement(MessageQueuePanel, {
  rows: [{ id: 21, mid: 3, msgtype: 1, msgflag: 0, message: longText }],
  onEdit() {}, onInsert() {}, onStopInsert() {}, onDelete() {},
}))
const clipMatch = /class="mqueue-t" title="[^"]*">([^<]*)</.exec(longHtml)
check('超 120 字截断成 120 字 + 省略号', clipMatch ? clipMatch[1] : '', '长'.repeat(120) + '…')
check('完整内容留在 title 里', longHtml.includes(`title="${longText}"`), true)

console.log('=== 6 插入信息在对话区的渲染（insert_msg 落库 → 单独样式展示）===')
const { historyMsg } = await import('./src/lib/appMessages.js')
const hm = historyMsg({
  id: 5, role: 'assistant', text: '本轮正文',
  rounds: [{ round: 1, text: '本轮正文', insert_msg: '并进来的补充信息' },
    { round: 2, text: '第二轮正文' }],
})
check('insert_msg 映射成 insertMsg', hm.rounds[0].insertMsg, '并进来的补充信息')
check('没有 insert_msg 的轮次是空串', hm.rounds[1].insertMsg, '')
check('rounds 条数不变', hm.rounds.length, 2)

// 对话正文组件的渲染块：RoundBlock 把 insertMsg **单独成块**（.rins + 「插入」标签）。
// 🔴 2026-11-01：渲染块已搬到 components/shared/ConvTimeline.jsx ⇒ 断言跟着真源走；
//    真 app 里的渲染由 L3 的 verify_round_cards.py 把关。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'Conv.jsx'))) return c
  }
  return path.resolve(here, '..')
}
const convSrc = fs.readFileSync(
  path.join(webuiRoot(), 'src', 'components', 'shared', 'ConvTimeline.jsx'), 'utf8')
// 🔴 #2 起读点统一走 textOf()（普通字符串与分块都吃）⇒ 断言跟着真源走。
check('轮块从 blk.insertMsg 取插入文本', /const insert = textOf\(blk\.insertMsg\)/.test(convSrc), true)
check('插入信息单独成块 .rins', /className="rins"/.test(convSrc), true)
check('插入块带「插入」标签', /className="rins-tag">插入</.test(convSrc), true)
check('插入文本走 Markdown 渲染', /className="rins-b"><Markdown text=\{insert\}/.test(convSrc), true)
check('插入块排在思考/正文之前', convSrc.indexOf('className="rins"') < convSrc.indexOf('<ThinkingBlock'), true)

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)
