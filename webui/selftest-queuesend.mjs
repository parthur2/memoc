// selftest-queuesend.mjs —— 发送决策与发送钮自检（队列空⇒直接发送 / 非空⇒排队 / 发送钮恒在）。
// 跑法（webui 目录）：esbuild selftest-queuesend.mjs --bundle --platform=node --format=esm --jsx=automatic --packages=external --outfile=tmp/queuesend_selftest.bundle.mjs && node tmp/queuesend_selftest.bundle.mjs
// 覆盖：纯函数（队列分类 / 发送方式决策 / 直接发送的插入项并入）+ ComposerBar 渲染 + 源码契约（防复活）。

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

globalThis.window = {
  addEventListener() {}, removeEventListener() {},
  onCppEvent: null, onCppResult: null,
}

const { splitQueueRows, decideSendMode, buildDirectSendOptions, SEND_MODE_DIRECT, SEND_MODE_QUEUE } =
  await import('./src/lib/queueSend.js')
const { createElement } = await import('react')
const { renderToStaticMarkup } = await import('react-dom/server')
const { default: ComposerBar } = await import('./src/components/zone/col/ComposerBar.jsx')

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

// webui 根目录（脚本可能从仓库根跑）。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'ComposerBar.jsx'))) return c
  }
  return path.resolve(here, '..')
}

function readSrc(rel) {
  return fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
}

// 仓库根（后端源码在 webui 之外）：找得到 src/midware/chat/queue_pump.cpp 的那层。
function repoRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'midware', 'chat', 'queue_pump.cpp'))) return c
  }
  return path.resolve(here, '..')
}

function readRepo(rel) {
  return fs.readFileSync(path.join(repoRoot(), rel), 'utf8')
}

// 取某个函数体的源码（按花括号配平）。
function bodyOf(src, sig) {
  const at = src.indexOf(sig)
  if (at < 0) return ''
  let i = src.indexOf('{', at)
  let depth = 0
  for (let k = i; k < src.length; k += 1) {
    if (src[k] === '{') depth += 1
    else if (src[k] === '}') {
      depth -= 1
      if (depth === 0) return src.slice(i, k + 1)
    }
  }
  return ''
}

console.log('=== 1 队列行分类（splitQueueRows）===')
const ROWS = [
  { id: 1, msgflag: 0, message: '待发普通项' },
  { id: 2, msgflag: 1, message: '插入项' },
  { id: 3, msgflag: 0, message: '另一条待发' },
]
const split = splitQueueRows(ROWS)
check('待发普通项 2 条', split.pending.map((r) => r.id), [1, 3])
check('插入项 1 条', split.inserts.map((r) => r.id), [2])
check('空数组 => 空', splitQueueRows([]), { pending: [], inserts: [] })
check('非数组 => 空（脏数据不炸）', splitQueueRows(null), { pending: [], inserts: [] })
check('msgflag 缺失 => 算待发普通项', splitQueueRows([{ id: 9 }]).pending.length, 1)

console.log('=== 2 发送方式决策（decideSendMode）===')
check('空闲 + 队列空 => 直接发送', decideSendMode({ busy: false, peekOk: true, pendingCount: 0 }), SEND_MODE_DIRECT)
check('空闲 + 队列非空 => 排队', decideSendMode({ busy: false, peekOk: true, pendingCount: 1 }), SEND_MODE_QUEUE)
check('会话忙 + 队列空 => 排队', decideSendMode({ busy: true, peekOk: true, pendingCount: 0 }), SEND_MODE_QUEUE)
check('会话忙 + 队列非空 => 排队', decideSendMode({ busy: true, peekOk: true, pendingCount: 3 }), SEND_MODE_QUEUE)
check('队列状态查不到 => 保守排队', decideSendMode({ busy: false, peekOk: false, pendingCount: 0 }), SEND_MODE_QUEUE)
check('只有插入项（pending=0）⇒ 直接发送', decideSendMode({ busy: false, peekOk: true, pendingCount: 0 }), SEND_MODE_DIRECT)
// 🔴 上次收口失败（LLM 调用失败等）⇒ 任务没做完 ⇒ 用户新发的消息直接发送（不入队），
//    否则队列非空 ⇒ 用户重发也进队列 ⇒ 谁都跑不起来（死锁）。
check('上次收口失败 + 队列非空 => 直接发送（不许被排队消息抢占）',
  decideSendMode({ busy: false, peekOk: true, pendingCount: 2, lastFailed: true }), SEND_MODE_DIRECT)
check('上次收口失败 + 会话忙 => 仍排队（这一轮还没结束）',
  decideSendMode({ busy: true, peekOk: true, pendingCount: 2, lastFailed: true }), SEND_MODE_QUEUE)
check('lastFailed 缺省（老调用方）=> 按队列非空排队',
  decideSendMode({ busy: false, peekOk: true, pendingCount: 1 }), SEND_MODE_QUEUE)

console.log('=== 3 直接发送时并入插入项（buildDirectSendOptions）===')
const opts = buildDirectSendOptions([{ id: 7, message: '补充一' }, { id: 8, message: '补充二' }])
check('插入项行 id 随 chat_start 下发（后端跑起来后删行）', opts.queueIds, [7, 8])
check('插入文本拼进 insert_msg', opts.insertMsg, '补充一\n补充二')
check('没有插入项 => 空', buildDirectSendOptions([]), { queueIds: [], insertMsg: '' })
check('脏 id（<=0）被滤掉', buildDirectSendOptions([{ id: 0, message: 'x' }]).queueIds, [])

console.log('=== 4 ComposerBar 渲染：发送钮任何时候都在 ===')
const busyHtml = renderToStaticMarkup(createElement(ComposerBar, {
  narrow: false, disabled: false, busy: true, attBusy: false, refEnabled: true,
  onPickAttach() {}, onPickImage() {}, onOpenRef() {}, onStop() {}, onSend() {},
  projectMenu: null, modelMenu: null,
}))
const idleHtml = renderToStaticMarkup(createElement(ComposerBar, {
  narrow: false, disabled: false, busy: false, attBusy: false, refEnabled: true,
  onPickAttach() {}, onPickImage() {}, onOpenRef() {}, onStop() {}, onSend() {},
  projectMenu: null, modelMenu: null,
}))

// 精确取 class="send" 的按钮（class="send stop" 不算 —— 引号闭合后才是它）。
function buttonsOf(html, cls) {
  const re = new RegExp(`<button class="${cls}"[\\s\\S]*?</button>`, 'g')
  return html.match(re) || []
}
const idleSend = buttonsOf(idleHtml, 'send')
const busySend = buttonsOf(busyHtml, 'send')
const busyStop = buttonsOf(busyHtml, 'send stop')
check('闲时有发送按钮', idleSend.length, 1)
check('闲时发送按钮里有图标', idleSend[0] ? idleSend[0].includes('<svg') : false, true)
check('忙时仍有发送按钮', busySend.length, 1)
check('忙时有中断本轮按钮', busyStop.length, 1)
check('忙时中断按钮里有图标', busyStop[0] ? busyStop[0].includes('<svg') : false, true)
check('忙时发送按钮里有图标', busySend[0] ? busySend[0].includes('<svg') : false, true)
check('忙时中断按钮在发送按钮**左侧**', busyHtml.indexOf('class="send stop"') < busyHtml.indexOf('class="send"'), true)
check('发送钮标题：空闲是「发送（Enter）」', idleHtml.includes('发送（Enter）'), true)
check('发送钮标题：忙时说明会排队', busyHtml.includes('排进待发队列'), true)

console.log('=== 5 源码契约（防复活）===')
const barSrc = readSrc('src/components/zone/col/ComposerBar.jsx')
const barBody = bodyOf(barSrc, 'function ComposerBarSend')
const busyBranch = (barBody.split('{busy ? (')[1] || '').split(') : null')[0] || ''
check('ComposerBarSend 存在', barBody.length > 0, true)
check('busy 分支里只有中断钮（不含发送图标）', busyBranch.includes('name="send"'), false)
check('busy 分支里是中断钮', busyBranch.includes('name="close"'), true)
check('发送钮在 busy 三元之外（任何时候都在）', barBody.includes('name="send"'), true)

const composerSrc = readSrc('src/components/zone/col/Composer.jsx')
// 🔴 定位串不钉「async」：附件改成后端读之后 doSend 里没有 await 了（sync/async 都算同一实现）。
const doSendBody = bodyOf(composerSrc, 'function doSend')
check('doSend 不再因 busy 拦截', /if \(busy \|\| attBusy\) return/.test(doSendBody), false)
check('doSend 只在读附件时拦', /if \(attBusy\) return/.test(doSendBody), true)
const keyBody = bodyOf(composerSrc, 'function composerKeyActions')
check('Enter 不再因 busy 拦截', keyBody.includes('!busy && !attBusy'), false)
check('Enter 只在读附件时拦', keyBody.includes('if (!attBusy) doSend()'), true)

const chatSrc = readSrc('src/app/useAppChat.js')
const sendBody = bodyOf(chatSrc, 'async function sendOrQueueImpl')
check('有直接发送分支', sendBody.includes('SEND_MODE_DIRECT'), true)
check('直接发送走 runRound（不是入队）', /SEND_MODE_DIRECT\)[\s\S]{0,200}runRound/.test(sendBody), true)
const directBranch = sendBody.split('SEND_MODE_DIRECT)')[1] || ''
check('直接发送分支里不调 enqueueText', directBranch.split('enqueueText')[0].includes('enqueueText'), false)
check('入队仍在（排队分支存在）', sendBody.includes('enqueueText'), true)
check('引入纯函数 queueSend', chatSrc.includes("from '../lib/queueSend'"), true)

const queueSrc = readSrc('src/app/useAppQueue.js')
check('peekQueue 存在', queueSrc.includes('async function peekQueue'), true)
check('peek 失败 => ok:false（保守排队）', /catch \(e\) \{\s*return \{ ok: false, rows: \[\](, lastFailed: false)? \}/.test(queueSrc), true)
// 🔴 peek 要把「上次收口失败」带出来：失败后用户新发的消息直接发送（不入队），
//    否则「队列非空 ⇒ 排队」会把重发也堵在队列里（死锁）。
check('peek 回传 lastFailed', /lastFailed: !!res\?\.lastFailed/.test(queueSrc), true)
check('发送决策把 lastFailed 喂给 decideSendMode', /lastFailed: peek\.lastFailed/.test(chatSrc), true)
check('useAppQueue 导出 peekQueue', /export function useAppQueue[\s\S]*peekQueue:/.test(queueSrc), true)
check('useAppQueue 导出 pumpQueue（请后端消费）', /export function useAppQueue[\s\S]*pumpQueue:/.test(queueSrc), true)

console.log('=== 6 队列消费归后端（前端不再自己消费队列）===')
check('前端没有队列消费循环', chatSrc.includes('pumpQueueImpl'), false)
check('前端不再窥探队首（takeQueue）', chatSrc.includes('takeQueue'), false)
check('前端不再乐观移除队列行（dropQueueRows）', chatSrc.includes('dropQueueRows'), false)
check('前端不再导出 takeQueue/dropQueueRows', /takeQueue:|dropQueueRows:/.test(queueSrc), false)
check('useAppQueue 只请后端消费（pumpQueue → queuePump）', queueSrc.includes('await queuePump('), true)

const pumpSrc = readRepo('src/midware/chat/queue_pump.cpp')
check('后端有队列消费者 queue_pump.cpp', pumpSrc.length > 0, true)
check('后端在 run 收口后自动续跑', pumpSrc.includes('PumpQueueAfterRound'), true)
check('后端续跑走公共起轮路径', pumpSrc.includes('LaunchChatRound'), true)
check('后端续跑用 -1 reqId（不与前端 pending 撞号）', pumpSrc.includes('kBackendReqId = -1'), true)
check('后端消费前先判会话忙', pumpSrc.includes('SessionBusy'), true)
check('后端有防死循环（同一条连续消费上限）', pumpSrc.includes('kMaxSameHeadRounds'), true)
check('后端支持「停止&插入」的优先级', pumpSrc.includes('priority_id'), true)

const runSrc = readRepo('src/midware/chat/chat_assemble_run.cpp')
check('run 收口调用 PumpQueueAfterRound', runSrc.includes('PumpQueueAfterRound(entry)'), true)
// 🔴 解绑现在走 RAII 守卫（ScopedFrameEmitter::reset → ClearFrameEmitterFor(自己的 sid)）：
//    顺序要求不变 —— 续跑必须排在**显式解绑之后**（否则新一轮 run 刚绑好的发射器被旧轮清掉）。
//    断言按真源判（emitter.reset() 在 PumpQueueAfterRound 之前），别改回找裸 ClearFrameEmitterFor。
check('续跑挂在解绑发射器**之后**（否则新 run 的事件会丢）',
  runSrc.indexOf('emitter.reset()') >= 0 &&
  runSrc.indexOf('emitter.reset()') < runSrc.indexOf('PumpQueueAfterRound(entry)'), true)

const launcherSrc = readRepo('src/midware/chat/chat_round_launcher.cpp')
check('起一轮的公共能力已抽到 chat_round_launcher', launcherSrc.includes('bool LaunchChatRound'), true)
check('chat_start 也走同一条起轮路径',
  readRepo('src/midware/chat/bridge_chat_start.cpp').includes('LaunchChatRound'), true)

const idleBody = bodyOf(chatSrc, 'async function onRoundIdleImpl')
check('会话空闲时先请后端消费队列', idleBody.includes('pumpQueue'), true)
check('会话空闲时刷待发面板', idleBody.includes('refreshQueue'), true)
check('会话空闲时对账（接管后端起的新一轮）', idleBody.includes('reconcileSession'), true)
check('本轮收口会请后端看一眼队列', /finishRoundImpl\(ctx, sid, streamMsg, ans, run\)[\s\S]{0,200}onRoundIdleImpl/.test(chatSrc), true)
check('接管收口也会请后端看一眼队列', /doneSeen\)[\s\S]{0,400}onRoundIdleImpl/.test(chatSrc), true)
check('useAppChat 导出 onRoundIdle', /export function useAppChat[\s\S]*onRoundIdle:/.test(chatSrc), true)
check('判死路径故意不请后端消费（防无限递归）', /forceCloseRun[\s\S]{0,900}故意不请后端消费队列/.test(chatSrc), true)
const appSrc = readSrc('src/App.jsx')
check('切回/打开会话时也会请后端看一眼队列', appSrc.includes('app.appChat.onRoundIdle(state.activeSessionId)'), true)
check('App 接线了会话对账（接管后端起的新一轮）', appSrc.includes('reconcileSession: (sid) => reconcileRef.current(sid)'), true)

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)
