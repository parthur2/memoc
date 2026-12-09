// selftest-queueinsert.mjs —— 队列「插入 / 停止&插入」的反馈契约（纯函数 + 源码契约）。
// 跑法（webui 目录）：esbuild selftest-queueinsert.mjs --bundle --platform=node --format=esm --jsx=automatic --packages=external --outfile=tmp/queueinsert_selftest.bundle.mjs && node tmp/queueinsert_selftest.bundle.mjs
// 覆盖：插入的乐观更新 / 停止&插入的三种反馈口径（不许静默）/ 中断反馈 / 子 Agent 终态回灌。

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

globalThis.window = {
  addEventListener() {}, removeEventListener() {},
  onCppEvent: null, onCppResult: null,
}

const { applyOptimisticInsert, stopInsertFeedback } = await import('./src/lib/queueSend.js')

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
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'Composer.jsx'))) return c
  }
  return path.resolve(here, '..')
}

function readSrc(rel) {
  return fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
}

// 取某个函数的函数体（按签名定位第一个 '{' 起配对）。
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

console.log('=== 1 纯函数：插入的乐观更新 ===')
{
  const rows = [{ id: 1, msgflag: 0, message: 'a' }, { id: 2, msgflag: 0, message: 'b' }]
  const next = applyOptimisticInsert(rows, 2)
  check('目标行被就地标成插入模式', next[1].msgflag, 1)
  check('其它行不受影响', next[0].msgflag, 0)
  check('原数组不被改（不可变更新）', rows[1].msgflag, 0)
  check('行数不变', next.length, 2)
  check('id 不存在时原样返回', applyOptimisticInsert(rows, 99).map((r) => r.msgflag), [0, 0])
  check('id 为 0 时不误伤第一行', applyOptimisticInsert(rows, 0).map((r) => r.msgflag), [0, 0])
  check('非数组入参不炸', applyOptimisticInsert(null, 1), [])
}

console.log('=== 2 纯函数：停止&插入的反馈口径 ===')
{
  const started = stopInsertFeedback({ ok: true, started: true, running: true }, false)
  check('后端已起轮 ⇒ started', started.kind, 'started')
  check('已起轮的文案说清', started.text.includes('新一轮'), true)

  const interrupting = stopInsertFeedback({ ok: true, started: false, running: true }, false)
  check('后端说在跑 ⇒ interrupting', interrupting.kind, 'interrupting')
  check('interrupting 文案提到中断', interrupting.text.includes('中断'), true)

  const byLive = stopInsertFeedback({ ok: true, started: false, running: false }, true)
  check('前端也认为在跑 ⇒ interrupting（后端状态可能滞后）', byLive.kind, 'interrupting')

  const failed = stopInsertFeedback({ ok: true, started: false, running: false }, false)
  check('都没起也没跑 ⇒ failed', failed.kind, 'failed')
  check('failed 文案说清「仍在队列里」', failed.text.includes('待发队列'), true)

  const bridgeErr = stopInsertFeedback({ ok: false, started: false, running: false, error: '桥超时' }, false)
  check('桥失败 ⇒ failed', bridgeErr.kind, 'failed')
  check('failed 文案带上原因', bridgeErr.text.includes('桥超时'), true)

  const nothing = stopInsertFeedback(null, false)
  check('回包为 null ⇒ failed（不许静默）', nothing.kind, 'failed')
  check('回包为 null 也有文案', nothing.text.length > 0, true)
}

console.log('=== 3 源码契约（防复活）===')
{
  const chatSrc = readSrc('src/app/useAppChat.js')
  const stopBody = bodyOf(chatSrc, 'async function stopAndInsertImpl')
  check('stopAndInsertImpl 存在', stopBody.length > 0, true)
  check('stopAndInsertImpl 看 started（不再静默）', stopBody.includes('started') || stopBody.includes('stopInsertFeedback'), true)
  check('stopAndInsertImpl 用 stopInsertFeedback 出文案', stopBody.includes('stopInsertFeedback'), true)
  check('stopAndInsertImpl 会提示（showToast）', stopBody.includes('showToast'), true)
  check('interrupting 时才去中断当前轮', stopBody.includes("fb.kind === 'interrupting'"), true)

  const queueSrc = readSrc('src/app/useAppQueue.js')
  const insertBody = bodyOf(queueSrc, 'async function queueInsert')
  check('queueInsert 存在', insertBody.length > 0, true)
  check('queueInsert 先乐观更新（不等后端写库）', insertBody.includes('applyOptimisticInsert'), true)
  check('queueInsert 乐观更新在 await 之前', insertBody.indexOf('applyOptimisticInsert') < insertBody.indexOf('await setQueueFlag'), true)
  check('queueInsert 失败时从库重拉（回滚）', insertBody.includes('refreshQueue'), true)
  check('queueInsert 提示里写清语义（并进下一条消息）', insertBody.includes('下一条'), true)
}

console.log('=== 4 源码契约：中断反馈（B1）===')
{
  const chatSrc = readSrc('src/app/useAppChat.js')
  const stopBody = bodyOf(chatSrc, 'function handleStopImpl')
  check('handleStopImpl 存在', stopBody.length > 0, true)
  check('handleStopImpl 立刻置「正在中断…」态', stopBody.includes('setStopping'), true)
  check('取消失败时把「正在中断…」态撤掉', stopBody.includes('stopping: false'), true)

  const composerSrc = readSrc('src/components/zone/col/Composer.jsx')
  check('Composer 有 stopping prop', composerSrc.includes('stopping = false'), true)
  check('Composer 渲染了「正在中断…」提示条', composerSrc.includes('ComposerStopHint'), true)

  const barSrc = readSrc('src/components/zone/col/ComposerBar.jsx')
  const sendBody = bodyOf(barSrc, 'function ComposerBarSend')
  check('中断按钮在 stopping 时禁用', sendBody.includes('disabled={!!stopping}'), true)
}

console.log('=== 5 源码契约：子 Agent 终态回灌（B7）===')
{
  const subSrc = readSrc('src/lib/subAgents.js')
  check('有 mergeSubAgentStatus', subSrc.includes('export function mergeSubAgentStatus'), true)
  const hydrateSrc = readSrc('src/lib/runmodel_hydrate.js')
  const hydrateBody = bodyOf(hydrateSrc, 'export function applyHydrateLogPage')
  check('applyHydrateLogPage 会回灌子 Agent 状态', hydrateBody.includes('mergeSubAgentStatus'), true)
  const modelsSrc = readSrc('src/lib/useRunModels.js')
  check('hydrateLogPage 的放行条件含 subs（否则回灌不进来）', modelsSrc.includes('rows.subs?.length'), true)
}

console.log(`\n=== selftest-queueinsert: ${passed} passed, ${failed} failed ===`)
process.exit(failed === 0 ? 0 : 1)
