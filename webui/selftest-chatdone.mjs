// selftest-chatdone.mjs —— chat_start 收口等待的「空闲超时」闸门自检
//
// 覆盖（用户 2026-10-25 报障「chatstart 失败：chatstart 超时：600s 内未收到 finish 事件」）：
import { createIdleGuard, decideIdleAction, IDLE_ACTION } from './src/lib/chatDoneGuard.js'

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
const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

console.log('=== 1 纯判定 decideIdleAction ===')
check('后端还在跑 ⇒ 续期', decideIdleAction('running', 0, 10), IDLE_ACTION.RENEW)
check('取消中 ⇒ 续期', decideIdleAction('cancelling', 3, 10), IDLE_ACTION.RENEW)
check('状态查不到 ⇒ 续期（别急着判死）', decideIdleAction('', 0, 10), IDLE_ACTION.RENEW)
check('后端已 idle ⇒ 立即失败（通道断了）', decideIdleAction('idle', 0, 10), IDLE_ACTION.FAIL)
check('续期用尽 ⇒ 失败（防永久挂死）', decideIdleAction('running', 10, 10), IDLE_ACTION.FAIL)
check('续期用尽 + 已 idle ⇒ 失败', decideIdleAction('idle', 10, 10), IDLE_ACTION.FAIL)

console.log('=== 2 运行时：后端一直在跑 ⇒ 不判死（长任务不再被误报超时）===')
{
  let status = 'running'
  const failures = []
  const guard = createIdleGuard({
    timeoutMs: 30,
    maxRenewals: 5,
    confirmMs: 10,
    checkStatus: async () => ({ status }),
    onFail: (s) => failures.push(s),
  })
  guard.arm()
  await sleep(160)
  check('连续 5 个静默窗口内没判死', failures.length, 0)
  check('续期计数在涨（说明确实在续）', guard.renewals() >= 3, true)
  guard.stop()
  await sleep(80)
  check('stop() 之后不再判死', failures.length, 0)
}

console.log('=== 3 运行时：后端已 idle ⇒ 失败，且连续两次 idle 才判（避开 finish 在路上的竞态）===')
{
  const failures = []
  let calls = 0
  const guard = createIdleGuard({
    timeoutMs: 40,
    maxRenewals: 5,
    confirmMs: 10,
    // 每次 fire 查两次：第一次查状态，第二次是「idle 时的复核」。
    // 前两次查询 = 第一轮（idle / running ⇒ 竞态）；之后 = idle / idle ⇒ 真断了。
    checkStatus: async () => {
      calls += 1
      const s = calls === 1 ? 'idle' : (calls === 2 ? 'running' : 'idle')
      return { status: s }
    },
    onFail: (s) => failures.push(s),
  })
  guard.arm()
  await sleep(70)
  check('单次 idle 只是竞态 ⇒ 没判死', failures.length, 0)
  await sleep(140)
  check('复核仍是 idle ⇒ 判失败', failures.length, 1)
  check('失败原因带 idle（界面提示「事件通道中断」）', failures[0], 'idle')
  guard.stop()
}

console.log('=== 4 运行时：续期用尽 ⇒ 判失败（后端永远 running 时界面不会永久挂死）===')
{
  const failures = []
  const guard = createIdleGuard({
    timeoutMs: 20,
    maxRenewals: 2,
    confirmMs: 5,
    checkStatus: async () => ({ status: 'running' }),
    onFail: (s) => failures.push(s),
  })
  guard.arm()
  await sleep(200)
  check('续期 2 次后判失败', failures.length, 1)
  check('失败原因不是 idle（⇒ 报「超时」而不是「通道中断」）', failures[0] === 'running', true)
  guard.stop()
}

console.log('=== 5 运行时：持续 arm() ⇒ 永不触发（这就是「空闲」不是「总时长」）===')
{
  const failures = []
  const guard = createIdleGuard({
    timeoutMs: 40,
    maxRenewals: 5,
    confirmMs: 5,
    checkStatus: async () => ({ status: 'running' }),
    onFail: (s) => failures.push(s),
  })
  for (let i = 0; i < 12; i += 1) {
    guard.arm()
    await sleep(20)
  }
  check('每 20ms 续一次 ⇒ 一直不判死', failures.length, 0)
  guard.stop()
}

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-roundblocks.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-chatdone.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/chatdone_selftest.bundle.mjs && node tmp/chatdone_selftest.bundle.mjs
//
//   1) 纯判定 decideIdleAction：后端还在跑 ⇒ 续期；已 idle ⇒ 立即失败；续期用尽 ⇒ 失败；
//   2) 运行时行为：长任务（后端一直 running）**不会**被判死（续期继续等）；
//   3) 运行时行为：后端已 idle 但 finish 没到 ⇒ 失败（连续两次 idle 才判，避开竞态）；
//   4) 运行时行为：arm() 重新计时 ⇒ 持续有事件时永不触发（这就是「空闲」而非「总时长」）。
