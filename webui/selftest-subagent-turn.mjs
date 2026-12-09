// selftest-subagent-turn.mjs —— 对话页右上角「Agent 工具栏」的子 Agent 过滤（只显示当前最新一轮）。
// 锁住：当前轮的轮号集合 / 父工具卡不在当前轮 ⇒ 不显示 / 在当前轮 ⇒ 显示 / 定位不到父轮但仍在跑 ⇒ 显示。
// 跑法：cd webui && esbuild selftest-subagent-turn.mjs --bundle --platform=node --format=esm --outfile=tmp/x.mjs && node tmp/x.mjs
import { currentTurnRounds, subAgentsOfCurrentTurn, isRunningAgent } from './src/lib/subAgents.js'

let passed = 0
let failed = 0
function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) { passed++; console.log(`PASS  ${name}`) }
  else { failed++; console.log(`FAIL  ${name}  => 实际 ${a} / 期望 ${e}`) }
}
function checkTrue(name, actual) { check(name, !!actual, true) }

// ---------- 1. 运行态判定 ----------
checkTrue('status 空 = 还在跑', isRunningAgent({ status: '' }))
checkTrue('created = 还在跑', isRunningAgent({ status: 'created' }))
checkTrue('running = 还在跑', isRunningAgent({ status: 'running' }))
check('done = 不在跑', isRunningAgent({ status: 'done' }), false)
check('failed = 不在跑', isRunningAgent({ status: 'failed' }), false)

// ---------- 2. 当前轮轮号集合 ----------
const MSGS = [
  { id: 1, role: 'user', content: '第一个问题' },
  { id: 2, role: 'assistant', rounds: [{ round: 1 }, { round: 2 }] },
  { id: 3, role: 'user', content: '第二个问题' },
  { id: 4, role: 'assistant', rounds: [{ round: 3 }, { round: 4 }] },
]
check('当前轮 = 最新一条 user 之后的 assistant', [...currentTurnRounds(MSGS)].sort(), [3, 4])
check('没有 user 消息 ⇒ 空集', [...currentTurnRounds([{ id: 1, role: 'assistant', rounds: [{ round: 1 }] }])], [])
check('消息数组为空 ⇒ 空集', [...currentTurnRounds(null)], [])

// ---------- 3. 按当前轮过滤子 Agent ----------
const FEED = [
  { key: 'tc1', round: 2 },
  { key: 'tc2', round: 4 },
]
const SUBS = {
  1: { subid: 1, toolKey: 'tc1', status: 'done' },     // 旧轮（第 2 轮）
  2: { subid: 2, toolKey: 'tc2', status: 'done' },     // 当前轮（第 4 轮）
  3: { subid: 3, toolKey: '', status: 'running' },      // 定位不到父轮但还在跑
  4: { subid: 4, toolKey: '', status: 'done' },         // 定位不到父轮且已结束
}
const kept = subAgentsOfCurrentTurn(SUBS, MSGS, FEED)
check('只留当前轮的子 Agent', Object.keys(kept).sort(), ['2', '3'])
check('旧轮的子 Agent 被剔除', kept['1'], undefined)
check('当前轮的子 Agent 保留', kept['2'].subid, 2)
check('定位不到父轮但还在跑 ⇒ 保留', kept['3'].status, 'running')
check('定位不到父轮且已结束 ⇒ 剔除', kept['4'], undefined)

// ---------- 4. 当前轮还没开始 ⇒ 不显示 ----------
check('当前轮没轮号 ⇒ 整个工具栏空', subAgentsOfCurrentTurn(SUBS, [], FEED), {})

// ---------- 5. 入参健壮 ----------
check('subAgents 为 null ⇒ 空', subAgentsOfCurrentTurn(null, MSGS, FEED), {})
check('feed 为空 ⇒ 只留还在跑的', Object.keys(subAgentsOfCurrentTurn(SUBS, MSGS, [])).sort(), ['3'])
