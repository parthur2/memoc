// selftest-subagents.mjs —— 子 Agent 归属判定自检（刷新后右上角方框 / 切到子 Agent 看历史）。
// 跑法（webui 目录）：esbuild selftest-subagents.mjs --bundle --platform=node --format=esm --jsx=automatic --packages=external --outfile=tmp/subagents_selftest.bundle.mjs && node tmp/subagents_selftest.bundle.mjs
// 覆盖：纯函数（当前轮的轮号集合 / 当前轮消息行号 / 当前轮子 Agent 过滤 / 历史子 Agent 落库映射 / 工具卡按数据取子 Agent）+ 源码契约（防复活：恢复路径的实时流定位键 + 工具卡不许拿 spawns_subagent 标志当门）。

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const mod = await import('./src/lib/subAgents.js')
// 缺导出时不抛异常中断（后面的断言才跑得到 ⇒ 一次看到全部红项）。
const call = (name, ...args) => (typeof mod[name] === 'function' ? mod[name](...args) : undefined)
const currentTurnRounds = (...a) => call('currentTurnRounds', ...a)
const currentTurnMessageId = (...a) => call('currentTurnMessageId', ...a)
const subAgentsOfCurrentTurn = (...a) => call('subAgentsOfCurrentTurn', ...a) || {}
const subAgentsFromHistory = (...a) => call('subAgentsFromHistory', ...a) || {}
const mergeSubAgentRounds = (...a) => (call('mergeSubAgentRounds', ...a) || {})
const subsOfCard = (...a) => call('subsOfCard', ...a) || []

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

// 子 Agent 模块的导出齐不齐（少一个 = 判定口径被改回旧版）。
check('子 Agent 模块导出齐（currentTurnMessageId 等）',
  ['currentTurnRounds', 'currentTurnMessageId', 'subAgentsOfCurrentTurn', 'subAgentsFromHistory', 'subsOfCard']
    .filter((k) => typeof mod[k] !== 'function'), [])

// webui 根目录（脚本可能从仓库根跑）。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'ComposerBar.jsx'))) return c
  }
  return path.resolve(here, '..')
}

// 仓库根（后端源码在 webui 之外）。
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

// ========== 场景：刷新后接管一个在跑的会话 ==========
// 库里那条助手消息只到 r86（r87 轮末才建行）⇒ 刷新后接管会另起一条占位助手消息。
const f5Messages = [
  { id: 'u1', role: 'user', dbId: 17 },
  { id: 'a1', role: 'assistant', dbId: 18, rounds: [{ round: 82 }, { round: 83 }, { round: 84 }, { round: 85 }, { round: 86 }] },
  { id: 'a2', role: 'assistant', rounds: [{ round: 87 }] },
]
const f5Feed = [{ key: 'h1', round: 87, toolcall_id: 908 }]

check('刷新后当前轮的轮号集合 = 库里那条 ∪ 占位那条', [...currentTurnRounds(f5Messages)].sort((a, b) => a - b), [82, 83, 84, 85, 86, 87])
check('刷新后当前轮的助手消息行号 = 库里那条的行号', currentTurnMessageId(f5Messages), 18)

const f5Subs = {
  23: { subid: 23, title: '继续完成 held-out 泛化测试', status: 'running', toolKey: 'h1', messageId: 18, rounds: {} },
  22: { subid: 22, title: '构建并执行 held-out 泛化测试', status: 'failed', toolKey: 'h0', messageId: 17, rounds: {} },
}
const f5Kept = subAgentsOfCurrentTurn(f5Subs, f5Messages, f5Feed)
check('刷新后正在跑的子 Agent 仍在右上角方框里', Object.keys(f5Kept).sort(), ['23'])
check('刷新后上一轮已结束的子 Agent 不在方框里', f5Kept['22'], undefined)

// 场景：实时（没有库行号的助手消息）⇒ 走轮号判定。
const liveMessages = [
  { id: 'u1', role: 'user' },
  { id: 'a1', role: 'assistant', rounds: [{ round: 5 }] },
]
check('实时场景当前轮没有消息行号', currentTurnMessageId(liveMessages), 0)
const liveKept = subAgentsOfCurrentTurn(
  { 7: { subid: 7, status: 'running', toolKey: 't1', rounds: {} } },
  liveMessages,
  [{ key: 't1', round: 5 }],
)
check('实时场景按父轮号判定（落在当前轮 ⇒ 保留）', Object.keys(liveKept), ['7'])
const liveDropped = subAgentsOfCurrentTurn(
  { 7: { subid: 7, status: 'done', toolKey: 't1', rounds: {} } },
  liveMessages,
  [{ key: 't1', round: 4 }],
)
check('实时场景父轮号不在当前轮 ⇒ 不保留', Object.keys(liveDropped), [])

// 场景：既没有落点也没消息行号 ⇒ 只有还在跑的才留（与实时路径同口径）。
check('没有落点的子 Agent：还在跑 ⇒ 保留',
  Object.keys(subAgentsOfCurrentTurn({ 9: { subid: 9, status: 'running', rounds: {} } }, liveMessages, [])), ['9'])
check('没有落点的子 Agent：已结束 ⇒ 不保留',
  Object.keys(subAgentsOfCurrentTurn({ 9: { subid: 9, status: 'done', rounds: {} } }, liveMessages, [])), [])

// ========== 历史路径：父调用出参为空（还在跑）也要留下 ==========
const histAgents = [
  { subid: 23, title: '继续完成 held-out 泛化测试', status_text: 'running', parent_toolcall_id: 0, message_id: 18, rounds: [] },
  { subid: 22, title: '构建并执行 held-out 泛化测试', status_text: 'failed', parent_toolcall_id: 879, message_id: 17, rounds: [] },
]
const histSubs = subAgentsFromHistory(histAgents, (id) => (id === 879 ? 'h0' : ''))
check('历史路径：父调用出参为空（还在跑）的子 Agent 不再被丢弃', Object.keys(histSubs).sort(), ['22', '23'])
check('历史路径：带出派生出它的父消息行号', histSubs['23']?.messageId, 18)
check('历史路径：认得到父调用时才有工具卡落点', [histSubs['22']?.toolKey, histSubs['23']?.toolKey], ['h0', ''])

// 合并实时与历史：实时那份没有 messageId ⇒ 不能把历史那份的判据弄丢。
const merged = { ...histSubs['23'], toolKey: 't1', rounds: {} }
check('合并后 messageId 仍在', merged.messageId, 18)
check('轮次合并：实时缺 token 时保留历史的', mergeSubAgentRounds({ 1: { round: 1, tokens: 100, tps: 20 } }, { 1: { round: 1, text: 'x' } })[1].tokens, 100)

// ========== 恢复路径（agent_resume）：卡上的子 Agent 流式内容 ==========
// 🔴 背景（用户 2026-11-03 报障）：agent_resume 跑完了，卡上的子 Agent 流式内容一动不动。
//    根因 = 恢复路径没把**父工具调用 id** 传给子 Agent 的事件转发器 ⇒ 事件带空 tool_call_id
//    ⇒ midware 查不到那张卡 ⇒ 整条事件被丢弃（前端永远收不到）。
const cardSubs = {
  7: { subid: 7, title: '被恢复的子 Agent', status: 'running', toolKey: 'k-resume', rounds: {} },
  8: { subid: 8, title: '原来派出去的子 Agent', status: 'done', toolKey: 'k-invoke', rounds: {} },
}
check('工具卡按数据取子 Agent：非调度工具（agent_resume）也拿得到',
  subsOfCard(cardSubs, { key: 'k-resume', is_scheduler: false }).map((s) => s.subid), [7])
check('工具卡按数据取子 Agent：没挂子 Agent 的卡拿不到',
  subsOfCard(cardSubs, { key: 'k-none', is_scheduler: false }).length, 0)
check('工具卡按数据取子 Agent：调度工具照旧拿到自己派生的',
  subsOfCard(cardSubs, { key: 'k-invoke', is_scheduler: true }).map((s) => s.subid), [8])

// ========== 源码契约（防复活）============
const linkSrc = readRepo('src/midware/_util/subagent_link.cpp')
check('后端父调用判定有「出参为空时按时序回退」', linkSrc.includes('parentCandidate') && linkSrc.includes('!c.output.empty()'), true)
const bridgeSrc = readRepo('src/midware/project/project_bridge_subagent.cpp')
check('后端回包带 message_id（派生出它的父消息行号）', bridgeSrc.includes('o.obj["message_id"]'), true)
check('后端回包给正在跑的那一轮补空正文轮', bridgeSrc.includes('emptyRoundValue'), true)

// 🔴 重开路径的定位键（漏了 ⇒ 子 Agent 的实时事件被 midware 整条丢弃）。
// 🔴 2026-11-03 语义改写：恢复路径搬到了 sub_agent_reopen.{h,cpp}（agent_resume 改为「重开」）。
const reopenSrc = readRepo('src/agent/product/subagent/sub_agent_reopen.cpp')
check('后端：重开路径把父工具调用 id 灌进 spec（实时流靠它定位到那张卡）',
  /spec\.parent_tool_call_id\s*=\s*parent_tool_call_id\s*;/.test(reopenSrc), true)
const toolsSrc = readRepo('src/agent/product/subagent/sub_agent_tools.cpp')
check('后端：agent_resume 把 tc.id 传下去（不传 ⇒ tool_call_id 为空 ⇒ 事件被丢弃）',
  toolsSrc.includes('parent_tool_call_id = tc.id') && toolsSrc.includes('parent_tool_call_id)'), true)

// 🔴 后端：agent_resume 现在**声明** spawns_subagent（它确实派生了新子 Agent）。
//    出参顶层 subids 只放新 subid ⇒ 历史挂载靠「顶层 subid + 这个标志」自动认得出。
const defsSrc = readRepo('src/agent/product/subagent/sub_agent_tools.cpp')
check('后端：agent_resume 的 ToolDef 声明 spawns_subagent（重开卡挂新子 Agent）',
  /"agent_resume",[\s\S]{0,2000}?"", "", true\}\);/.test(defsSrc), true)

// 🔴 前端：工具卡按**数据**取子 Agent，不许再拿 spawns_subagent 标志当门
//    （agent_resume 续跑子 Agent 但不声明那个标志 ⇒ 按标志取会把它挡掉）。
const convSrc = readRepo('webui/src/components/shared/ConvTimeline.jsx')
check('前端：工具卡用 subsOfCard 取子 Agent',
  convSrc.includes('subsOfCard(subAgents, r)'), true)
check('前端：工具卡不再用 spawns_subagent 标志当门',
  !convSrc.includes('isSchedulerTool(r) ? subAgentsOf'), true)

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)
