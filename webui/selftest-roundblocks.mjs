// selftest-roundblocks.mjs —— 对话区「每个 round 一个段落」的分段逻辑自检
//
// 覆盖（用户投诉：`.tc` 工具调用卡片全堆在对话最下面）：
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

// streamBuffer.js 用 requestAnimationFrame（浏览器 API）—— node 里补个等价实现。
globalThis.requestAnimationFrame = (cb) => setTimeout(() => cb(Date.now()), 0)
globalThis.cancelAnimationFrame = (id) => clearTimeout(id)
// sessions.js → bridge.js → bridge_core.js 在**模块顶层**注册 window.onCppResult
// ⇒ node 里没有 window 会直接 ReferenceError。补一个最小壳（桥真跑时才有 cppBridge）。
globalThis.window = globalThis.window || {}

const { ensureBlock, appendBlock, touchBlock, groupCardsByRound, coveredRounds,
  partitionOrphanCards, ownerIndexOfRound } =
  await import('./src/lib/roundBlocks.js')
// 🔴 轮块正文/思考是**分块文本**（#2 起）⇒ 断言必须走 textOf() 读，不能直接拿对象比字符串。
const { textOf } = await import('./src/lib/chunkText.js')
const { sessionReducer, initialSessionState, makeSession } = await import('./src/lib/sessions.js')
const { queueDelta, closeStream } = await import('./src/lib/streamBuffer.js')
const { historyMsg } = await import('./src/lib/appMessages.js')

// 定位 webui 根：bundle 落在 webui/tmp/（→ 上级），或运行时 cwd 就是 webui。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'Conv.jsx'))) return c
  }
  return path.resolve(here, '..')
}
function readSrc(rel) {
  return fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
}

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
    console.log(`FAIL  ${name}  ⇒ 实际 ${a} / 期望 ${e}`)
  }
}
function checkTrue(name, actual) { check(name, !!actual, true) }

console.log('=== 1 roundBlocks 纯函数 ===')
let b = ensureBlock([], 3)
check('首次建块 → 1 块', b.list.length, 1)
check('块轮号', b.hit.round, 3)
b = ensureBlock(b.list, 3)
check('同轮不重复建块', b.list.length, 1)
b = ensureBlock(b.list, 4)
check('新轮另起一块', b.list.length, 2)
check('轮号 0 并入最后一块（不另起）', ensureBlock(b.list, 0).list.length, 2)

let blocks = appendBlock(undefined, 1, 'text', '甲')
check('appendBlock 建块', blocks.length, 1)
check('正文进了 r1', textOf(blocks[0].text), '甲')
blocks = appendBlock(blocks, 1, 'text', '乙')
check('同轮追加', textOf(blocks[0].text), '甲乙')
blocks = appendBlock(blocks, 2, 'reasoning', '想')
check('新轮思考另起块', blocks.length, 2)
check('r2 只有思考', [textOf(blocks[1].text), textOf(blocks[1].reasoning)], ['', '想'])
check('appendBlock 空增量不加块', appendBlock(blocks, 3, 'text', '').length, 2)

blocks = touchBlock([], 5)
check('touchBlock 建空块（给只有工具调用的轮留位置）', [blocks.length, blocks[0].round, blocks[0].text], [1, 5, ''])
check('touchBlock 幂等', touchBlock(blocks, 5).length, 1)
check('touchBlock 轮号 0 不建块', touchBlock(blocks, 0).length, 1)

const grouped = groupCardsByRound([{ round: 1 }, { round: 2 }, { round: 1 }, { round: 0 }])
check('工具行按轮分组', [grouped.get(1).length, grouped.get(2).length, grouped.get(0).length], [2, 1, 1])
check('覆盖轮号集合', [...coveredRounds([{ rounds: [{ round: 1 }, { round: 3 }] }])].sort(), [1, 3])
check('无轮块的消息不覆盖任何轮', coveredRounds([{ rounds: [] }]).size, 0)

console.log('=== 1b 孤儿工具卡分档（用户 2026-10-25 报障：工具卡整片掉到「更早轮次」下面）===')
// 复刻真机现场（build/release/.memoc/workspace/1/0/project.db 的 convId=57）：
//   收口被「600s 总超时」打断 ⇒ 消息的轮块停在 r7，而 feed 仍收 r8..r11 的工具事件
//   ⇒ covered 落后于 feed ⇒ 晚到的 4 张卡全被误判成「孤儿」⇒ 掉进「更早轮次」块
//   ⇒ 界面与 roundlist 对不上。正确口径：这 4 张卡是**当前消息的执行轮** ⇒ 就地补轮块。
const liveFeed = []
for (let r = 1; r <= 11; r += 1) liveFeed.push({ key: `t${r}-1-file_write`, round: r, step: 1, name: 'file_write' })
const liveMsgs = [{ id: 1, role: 'assistant', rounds: [1, 2, 3, 4, 5, 6, 7].map((r) => ({ round: r })) }]
const livePart = partitionOrphanCards(liveFeed, coveredRounds(liveMsgs), false)
check('收口被打断：更早轮次（older）为空', livePart.older.length, 0)
check('收口被打断：晚到的 r8..r11 判为「轮块缺失」而不是「更早」',
  livePart.missing.map((r) => r.round), [8, 9, 10, 11])
check('轮块缺失的卡按轮分组后仍是 4 个轮块',
  [...groupCardsByRound(livePart.missing).keys()], [8, 9, 10, 11])
check('最小已加载轮号 = 1', livePart.minCovered, 1)

// 历史分页场景：加载的是最新一页（r10..r17），feed 里还有更早的 r1..r9
//   ⇒ 那 9 轮才是真的「更早轮次」（尚未加载）⇒ 仍走「更早轮次」块口径。
//   🔴 hasMore=true 表示「库里还有更早的消息没加载」⇒ r1..r9 判 older。
const pageFeed = []
for (let r = 1; r <= 17; r += 1) pageFeed.push({ key: `t${r}-1-x`, round: r, step: 1, name: 'file_write' })
const pageMsgs = [{ id: 2, role: 'assistant', rounds: [10, 11, 12, 13, 14, 15, 16, 17].map((r) => ({ round: r })) }]
const pagePart = partitionOrphanCards(pageFeed, coveredRounds(pageMsgs), true)
check('分页（还有更早消息）：r1..r9 判为「更早轮次」', pagePart.older.map((r) => r.round), [1, 2, 3, 4, 5, 6, 7, 8, 9])
check('分页（还有更早消息）：没有「轮块缺失」', pagePart.missing.length, 0)
check('分页（还有更早消息）：最小已加载轮号 = 10', pagePart.minCovered, 10)

// 🔴 关键边界（真机闸门 verify_orphan_cards_ui.py 抓到的漏洞）：
//   roundlist 的轮次行是**轮末**才建的，工具行是**轮内**就落 ⇒ 轮被打断时该轮有工具行、没有轮次行。
//   若缺的是**已加载窗口的第一轮**（轮号 < minCovered），单看轮号会误判成「更早轮次」
//   ⇒ 工具卡又掉进「更早轮次」块（正是用户 2026-10-25 报障的现象）。
//   区分靠 hasMore：false ⇒ 所有消息都已加载 ⇒ 没被覆盖的轮只能是「轮次行缺失」⇒ 一律补块。
const gapFeed = [{ key: 'g1', round: 1, step: 1, name: 'shell' }, { key: 'g2', round: 2, step: 1, name: 'shell' }]
const gapMsgs = [{ id: 5, role: 'assistant', rounds: [{ round: 2 }, { round: 3 }] }]
const gapPart = partitionOrphanCards(gapFeed, coveredRounds(gapMsgs), false)
check('缺最小轮 + 消息已全部加载 ⇒ r1 判「轮块缺失」（不是更早轮次）',
  gapPart.missing.map((r) => r.round), [1])
check('缺最小轮 + 消息已全部加载 ⇒ 没有「更早轮次」', gapPart.older.length, 0)
const gapMore = partitionOrphanCards(gapFeed, coveredRounds(gapMsgs), true)
check('缺最小轮 + 还有更早消息 ⇒ r1 判「更早轮次」（等翻页加载）',
  gapMore.older.map((r) => r.round), [1])
check('缺最小轮 + 还有更早消息 ⇒ 没有「轮块缺失」', gapMore.missing.length, 0)

// 轮号 0（协议没带轮号）⇒ 无处可挂 ⇒ 永远走「更早轮次」（不凭空补 r0 块）
const zeroPart = partitionOrphanCards(
  [{ key: 'z', round: 0 }, { key: 'z2', round: 5 }], new Set([5]), false)
check('轮号 0 的卡判「更早轮次」（不补 r0 块）', zeroPart.older.map((r) => r.round), [0])
check('轮号 0 的卡不进「轮块缺失」', zeroPart.missing.length, 0)

// 老数据（没有轮块机制）⇒ covered 为空 ⇒ 没有轮块可挂 ⇒ 这批卡**就地补块**，
// 不许凭空消失（老数据的历史里工具卡本来就在对话区显示，藏起来等于丢数据）。
const legacyPart = partitionOrphanCards([{ key: 'a', round: 3 }, { key: 'b', round: 0 }], new Set())
check('无轮块机制 ⇒ 全部按「轮块缺失」就地补块', legacyPart.missing.length, 2)
check('无轮块机制 ⇒ 没有「更早分页」', legacyPart.older.length, 0)

// 归属：轮块缺失的卡该挂到哪条消息下（时间序最贴近的那条）
const ownerMsgs = [
  { id: 3, role: 'assistant', rounds: [{ round: 1 }, { round: 2 }] },
  { id: 4, role: 'assistant', rounds: [{ round: 5 }, { round: 6 }] },
]
check('r3 归属到它前面那条消息', ownerIndexOfRound(ownerMsgs, 3), 0)
check('r7 归属到它前面那条消息', ownerIndexOfRound(ownerMsgs, 7), 1)
check('r4 在两条消息之间 ⇒ 归到前一条', ownerIndexOfRound(ownerMsgs, 4), 0)
check('没有消息能接 ⇒ -1', ownerIndexOfRound([], 3), -1)

console.log('=== 2 reducer：正文/思考按轮拆开 ===')
const sid = 'sid-rblk'
let st = sessionReducer(initialSessionState, { type: 'create', session: makeSession({ id: sid }), makeActive: true })
const mid = 7
st = sessionReducer(st, { type: 'appendMessage', sid, message: { id: mid, role: 'assistant', content: '', time: '00:00' } })
st = sessionReducer(st, { type: 'appendDelta', sid, messageId: mid, delta: '轮一', round: 1 })
st = sessionReducer(st, { type: 'appendDelta', sid, messageId: mid, delta: '正文', round: 2 })
let m = st.sessions[sid].messages[0]
check('两轮 ⇒ 两个轮块', m.rounds.length, 2)
check('轮块轮号', m.rounds.map((r) => r.round), [1, 2])
check('各轮正文分开', m.rounds.map((r) => textOf(r.text)), ['轮一', '正文'])
check('整条正文仍然累加（兼容其它消费方）', textOf(m.content), '轮一正文')

st = sessionReducer(st, { type: 'appendReasoning', sid, messageId: mid, delta: '想', round: 2 })
m = st.sessions[sid].messages[0]
check('思考进对应轮块', textOf(m.rounds[1].reasoning), '想')
check('整条思考累加', textOf(m.reasoning), '想')
check('思考增量 ⇒ 该轮 live（动态图标 + 跑马灯）', m.rounds[1].live, true)
check('其它轮不 live', m.rounds[0].live, false)

st = sessionReducer(st, { type: 'appendDelta', sid, messageId: mid, delta: '正文二', round: 2 })
m = st.sessions[sid].messages[0]
check('正文到达 ⇒ 该轮思考结束（固定显示）', m.rounds[1].live, false)

st = sessionReducer(st, { type: 'touchRound', sid, messageId: mid, round: 3 })
m = st.sessions[sid].messages[0]
check('touchRound 建空轮块（工具卡有位置）', m.rounds.length, 3)
check('空轮块无正文', m.rounds[2].text, '')
check('工具轮不抢 live 标记', m.rounds[2].live, false)

st = sessionReducer(st, { type: 'settleMessage', sid, messageId: mid, content: '轮三正文' })
m = st.sessions[sid].messages[0]
check('收口后轮块保留（工具卡的归属不受影响）', m.rounds.length, 3)
check('收口后轮号不变', m.rounds.map((r) => r.round), [1, 2, 3])
check('收口只覆盖末轮正文', m.rounds.map((r) => textOf(r.text)), ['轮一', '正文正文二', '轮三正文'])
check('收口后整条正文 = 各轮正文顺次拼接', m.content, '轮一正文正文二轮三正文')
check('收口后末轮不再 live（动态图标停）', m.rounds[2].live, false)

// 🔴 收口口径（用户 2026-10-21 报障：工具卡全堆在对话最下面）：
//   后端 finish / done 给的正文 = `assistant_stream_text` = **末轮正文**（累加器每轮清空），
//   前端已流出的是**全轮拼接** ⇒ 多轮任务收口必然「对不上」。
//   若收口时清空轮块 ⇒ 助手消息退回整块渲染 ⇒ 工具卡全成孤儿、堆到对话最下面。
const sid2 = 'sid-rblk-2'
let st2 = sessionReducer(initialSessionState, { type: 'create', session: makeSession({ id: sid2 }), makeActive: true })
st2 = sessionReducer(st2, { type: 'appendMessage', sid: sid2, message: { id: 9, role: 'assistant', content: '', time: '00:00' } })
st2 = sessionReducer(st2, { type: 'appendDelta', sid: sid2, messageId: 9, delta: '一', round: 1 })
st2 = sessionReducer(st2, { type: 'appendDelta', sid: sid2, messageId: 9, delta: '二', round: 2 })
st2 = sessionReducer(st2, { type: 'settleMessage', sid: sid2, messageId: 9, content: '二' })
let m2 = st2.sessions[sid2].messages[0]
check('多轮收口：轮块还在（两轮）', m2.rounds.length, 2)
check('多轮收口：末轮取后端权威正文', m2.rounds.map((r) => textOf(r.text)), ['一', '二'])
check('多轮收口：整条正文仍含全部轮次', m2.content, '一二')
check('多轮收口：轮号集合覆盖两轮（工具卡挂得上）', [...coveredRounds([m2])].sort(), [1, 2])

// 没有轮块（消息压根没有逐轮内容）⇒ 收口退回「整条覆盖」老口径。
// 注：appendDelta 不带轮号时会建一个 round=0 的块（见 roundBlocks.ensureBlock），
//     所以「无轮块」只能用没有逐轮内容的消息来构造。
const sid3 = 'sid-rblk-3'
let st3 = sessionReducer(initialSessionState, { type: 'create', session: makeSession({ id: sid3 }), makeActive: true })
st3 = sessionReducer(st3, { type: 'appendMessage', sid: sid3, message: { id: 11, role: 'assistant', content: '旧正文', time: '00:00' } })
st3 = sessionReducer(st3, { type: 'settleMessage', sid: sid3, messageId: 11, content: '最终内容' })
let m3 = st3.sessions[sid3].messages[0]
check('无轮块时收口 = 整条覆盖', m3.content, '最终内容')
check('无轮块时收口后仍无轮块', (m3.rounds || []).length, 0)

console.log('=== 3 streamBuffer：轮号变 ⇒ 立刻发上一轮余量 ===')
const streams = new Map()
const sent = []
const dispatch = (a) => sent.push(a)
streams.set('S', { messageId: 1, buf: '', bufRound: 0, rafId: 0, acc: '' })
queueDelta(streams, 'S', '一', dispatch, 1)
check('同轮增量先攒着（合帧）', sent.length, 0)
queueDelta(streams, 'S', '二', dispatch, 2)
check('轮号一变立刻发上一轮余量（两轮不并段）', sent.length, 1)
check('先发的是 r1 的增量', [sent[0].delta, sent[0].round], ['一', 1])
await new Promise((r) => setTimeout(r, 20))
check('下一帧发出 r2 的增量', sent.length, 2)
check('r2 增量带自己的轮号', [sent[1].delta, sent[1].round], ['二', 2])
const acc = closeStream(streams, 'S', '', dispatch)
check('closeStream 收口累计', acc, '一二')
check('closeStream 后流已删', streams.has('S'), false)

// 收口：最终内容**不是**已流出内容的续写（后端给的是末轮正文）⇒ 发 settleMessage，
// 绝不能发「整条覆盖」——那会把轮块清空 ⇒ 工具卡失去归属 ⇒ 全堆到对话最下面。
const streams2 = new Map()
const sent2 = []
streams2.set('T', { messageId: 2, buf: '', bufRound: 0, rafId: 0, acc: '一轮正文二轮正文' })
closeStream(streams2, 'T', '二轮正文', (a) => sent2.push(a))
check('收口对不上 ⇒ 发 settleMessage（不清轮块）', sent2.map((a) => a.type), ['settleMessage'])
check('settleMessage 带最终内容', sent2[0].content, '二轮正文')

// 最终内容是已流出内容的续写 ⇒ 仍走 appendDelta 补尾巴（轮块结构不动）。
const streams3 = new Map()
const sent3 = []
streams3.set('U', { messageId: 3, buf: '', bufRound: 0, rafId: 0, acc: '前半' })
closeStream(streams3, 'U', '前半尾巴', (a) => sent3.push(a))
check('最终内容是续写 ⇒ appendDelta 补尾巴', sent3.map((a) => a.type), ['appendDelta'])

console.log('=== 3b 实时全流程：三轮 + 两次工具调用 ⇒ 收口后轮块仍在、正文各归各位 ===')
// 复刻真机时序（uipc 事件到达顺序）：
//   content(r=1) → tool(r=1) → content(r=2) → tool(r=2) → content(r=3) → finish(summary=末轮正文)
// 工具事件**立即** dispatch（touchRound 建轮块），正文走 rAF 合帧（晚一拍 flush）⇒
// 收口前正文可能一次性灌进最后一块。轮号必须一路透传，否则各轮正文互相覆盖、只剩末轮。
const liveSid = 'sid-live'
let liveSt = sessionReducer(initialSessionState, { type: 'create', session: makeSession({ id: liveSid }), makeActive: true })
liveSt = sessionReducer(liveSt, { type: 'appendMessage', sid: liveSid, message: { id: 21, role: 'assistant', content: '', time: '00:00' } })
const liveStreams = new Map()
liveStreams.set(liveSid, { messageId: 21, buf: '', bufRound: 0, rafId: 0, acc: '' })
const liveDispatch = (a) => { liveSt = sessionReducer(liveSt, a) }
const liveQ = (delta, round) => queueDelta(liveStreams, liveSid, delta, liveDispatch, round)
liveQ('轮一正文。', 1)
await new Promise((r) => setTimeout(r, 20))
liveDispatch({ type: 'touchRound', sid: liveSid, messageId: 21, round: 1 })
liveQ('轮二正文。', 2)
await new Promise((r) => setTimeout(r, 20))
liveDispatch({ type: 'touchRound', sid: liveSid, messageId: 21, round: 2 })
liveQ('轮三正文。', 3)
await new Promise((r) => setTimeout(r, 20))
closeStream(liveStreams, liveSid, '轮三正文。', liveDispatch)
let liveMsg = liveSt.sessions[liveSid].messages[0]
check('实时三轮 ⇒ 三个轮块', liveMsg.rounds.length, 3)
check('实时各轮正文各归各位', liveMsg.rounds.map((r) => textOf(r.text)), ['轮一正文。', '轮二正文。', '轮三正文。'])
check('实时轮号 = 1/2/3', liveMsg.rounds.map((r) => r.round), [1, 2, 3])
check('实时收口后整条正文 = 各轮拼接（不丢前几轮）', liveMsg.content, '轮一正文。轮二正文。轮三正文。')
check('实时收口后轮号集合覆盖 1/2/3（工具卡挂得上）', [...coveredRounds([liveMsg])].sort(), [1, 2, 3])

console.log('=== 4 历史回包：rounds[] 进前端消息模型 ===')
const hm = historyMsg({
  id: 3, role: 'assistant', text: '轮一正文。轮二正文。', reasoning: '想',
  at_ms: 0, rounds: [{ round: 1, text: '轮一正文。', reasoning: '' }, { round: 2, text: '轮二正文。', reasoning: '想' }],
})
check('rounds 透传', hm.rounds.length, 2)
check('轮号', hm.rounds.map((r) => r.round), [1, 2])
check('各轮正文', hm.rounds.map((r) => r.text), ['轮一正文。', '轮二正文。'])
check('整条正文仍保留（兼容标题等消费方）', hm.content, '轮一正文。轮二正文。')
check('无 rounds 的老数据 ⇒ 空数组（前端回落整条渲染）', historyMsg({ id: 4, role: 'assistant', text: 'x' }).rounds.length, 0)

console.log('=== 5 静态契约：工具卡按轮取，不再堆在最后一条消息下 ===')
// 🔴 2026-11-01：轮块的**渲染**已搬到 components/shared/ConvTimeline.jsx（col/Conv.jsx 只剩壳与编排）
//    ⇒ 契约对着**两份合起来**判：正向「实现搬哪儿都算」，反向「任一份里出现都算违规」。
const convSrc = [
  readSrc(path.join('src', 'components', 'zone', 'col', 'Conv.jsx')),
  readSrc(path.join('src', 'components', 'shared', 'ConvTimeline.jsx')),
].join('\n')
checkTrue('对话正文 按轮取工具卡', /cards\?\.get\(b\.round\)/.test(convSrc))
checkTrue('对话正文 有轮块容器 .rblk', /className="rblk"/.test(convSrc))
check('对话正文 不再把工具卡挂最后一条助手消息', /lastAssistantId/.test(convSrc), false)
check('对话正文 不再取 feed 末 12 条当摘要', /feed\.slice\(-12\)/.test(convSrc), false)
const useAppChatSrc = readSrc(path.join('src', 'app', 'useAppChat.js'))
// 🔴 流式事件的处理已抽到 src/app/streamEvents.js（发起方 runRound 与接管方 reattachRun 共用一份）。
//    轮号透传的契约因此落在那个模块里 —— 这里跟着改，别让检查指着一个空壳文件。
const streamEventsSrc = readSrc(path.join('src', 'app', 'streamEvents.js'))
checkTrue('streamEvents 把 ev.r 传进正文增量', /queueDelta\(sid, ev\.text \?\? '', ev\.r\)/.test(streamEventsSrc))
// 🔴 包装层必须把轮号**接住并透传**给 streamBuffer：漏传 ⇒ 缓冲轮号恒 0 ⇒
//    各轮正文全灌进最后一块（前面的正文被覆盖、只剩末轮）⇒ 对话内容乱掉。
const useAppStateSrc = readSrc(path.join('src', 'app', 'useAppState.js'))
checkTrue('useAppState 的 queueDelta 包装层接住轮号', /const queueDelta = \(sid, delta, round\)/.test(useAppStateSrc))
checkTrue('useAppState 的 queueDelta 包装层把轮号透传给 streamBuffer',
  /queueDeltaImpl\(streamRef\.current, sid, delta, dispatch, round\)/.test(useAppStateSrc))
checkTrue('streamEvents 把 ev.r 传进思考增量', /appendReasoning[\s\S]{0,120}round: ev\.r/.test(streamEventsSrc))
checkTrue('streamEvents 工具事件给该轮留位置', /type: 'touchRound'/.test(streamEventsSrc))
checkTrue('useAppChat 复用同一份流式事件处理（发起方与接管方不各写一份）',
  /createStreamRun/.test(useAppChatSrc) && /createStreamRun/.test(streamEventsSrc))

console.log('=== 6 静态契约：轮块缺失就地补块（「更早轮次」块已删除）===')
checkTrue('对话正文 用 partitionOrphanCards 分档',
  /partitionOrphanCards\(feed, covered, hasMore\)/.test(convSrc))
checkTrue('对话正文 把「轮块缺失」的卡交给 ownerIndexOfRound 找归属',
  /ownerIndexOfRound\(messages, round\)/.test(convSrc))
checkTrue('对话正文 渲染就地补出来的轮块（extraBlocks）', /extraBlocks\?\.length/.test(convSrc))
checkTrue('对话正文 仍分出 older（未加载的更早分页）与 missing（就地补块）',
  /older: olderCards, missing: missingCards/.test(convSrc))
checkTrue('对话正文 把 hasMore 传给 partitionOrphanCards（缺最小轮的判据）',
  /partitionOrphanCards\(feed, covered, hasMore\)/.test(convSrc))
check('对话正文 不再直接拿 feed 差集当孤儿（那是误判源）',
  /feed\.filter\(\(r\) => !covered\.has/.test(convSrc), false)
// 🔴 2026-10-25 用户要求：**删掉「更早轮次」块**（含它下面的那坨工具卡）。
//    源码层防复活：块名、渲染开关、条数上限都不许再出现。
checkTrue('对话正文 不再渲染「更早轮次」块（rblk-extra 已删）',
  !/rblk-extra/.test(convSrc))
checkTrue('对话正文 不再有孤儿卡渲染开关 showOrphanCards', !/showOrphanCards/.test(convSrc))
checkTrue('对话正文 不再有孤儿卡条数上限 ORPHAN_CARDS_MAX', !/ORPHAN_CARDS_MAX/.test(convSrc))
checkTrue('对话正文 只把「轮块缺失」的卡渲染进对话区（older 不进）',
  /olderCards\.length > 0/.test(convSrc) && !/orphans\.map/.test(convSrc))

console.log('=== 7 静态契约：收口等待是「空闲超时」不是「总超时」===')
const bridgeChatSrc = readSrc(path.join('src', 'lib', 'bridge_chat.js'))
const guardSrc = readSrc(path.join('src', 'lib', 'chatDoneGuard.js'))
checkTrue('bridge_chat 改用 createIdleGuard', /createIdleGuard\(/.test(bridgeChatSrc))
checkTrue('收到任何事件都重置空闲计时', /idleGuard\.arm\(\)/.test(bridgeChatSrc))
checkTrue('doneTimeout 只喂给空闲闸门（不再直接 setTimeout 当总超时）',
  /timeoutMs: doneTimeout/.test(bridgeChatSrc))
check('bridge_chat 不再用 setTimeout 直接当收口超时',
  /setTimeout\([^)]*doneTimeout/.test(bridgeChatSrc), false)
checkTrue('空闲闸门先问后端状态再决定续期还是失败', /checkStatus/.test(guardSrc))
checkTrue('空闲闸门连续两次 idle 才判通道断（避开 finish 在路上的竞态）',
  /confirmMs/.test(guardSrc) && /status === 'idle'/.test(guardSrc))
checkTrue('idle 连续两次才判失败', /idleStreak < 2/.test(bridgeChatSrc))

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-toollog.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-roundblocks.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/roundblocks_selftest.bundle.mjs && node tmp/roundblocks_selftest.bundle.mjs
//
//   1) roundBlocks.js 纯函数：按轮建块 / 追加 / 空轮占位 / 工具行按轮分组 / 覆盖轮号集合
//   2) sessions.js reducer：appendDelta / appendReasoning 带轮号 ⇒ 正文与思考**逐轮**拆开；
//      touchRound 给「只有工具调用」的那轮留位置；settleMessage 收口**只覆盖末轮**、
//      轮块结构保留（清空轮块 ⇒ 工具卡失去归属 ⇒ 全堆到对话最下面，用户 2026-10-21 报障）
//   3) streamBuffer.js：轮号一变**立刻**把上一轮攒的增量发出去（否则两轮正文并成一段）；
//      收口对不上时发 settleMessage（不是清空轮块的整条覆盖）
//   4) appMessages.js：历史回包的 rounds[] 原样带进前端消息模型
//   5) 静态契约（Conv.jsx）：工具卡按轮取（cards.get(round)），不再「挂最后一条助手消息」
