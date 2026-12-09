// selftest-subagent-history.mjs —— 子 Agent 历史回灌 / 调度工具卡体裁剪 / 卡头标题 / 日志页子 Agent 树
// 覆盖：切会话后子 Agent 对话不丢、调度工具卡不显示入参与返回 JSON、卡头显示任务标题、
//       日志页层级树里子 Agent 挂在派生它的那一轮之下、两个过滤器（只看告警 / 只看子 Agent）。
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

globalThis.window = globalThis.window || {}

const { toolLogsToFeedRows } = await import('./src/lib/toolLogRows.js')
const { subAgentsFromHistory, isSchedulerTool } = await import('./src/lib/subAgents.js')
const { runReducer, initialRunModel } = await import('./src/lib/runmodel.js')
const { normalizeTree, filterTree, treeStats } = await import('./src/lib/logTree.js')
const { subAgentNodes, attachSubAgents } = await import('./src/lib/subAgentLog.js')

function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'Conv.jsx'))) return c
  }
  return path.resolve(here, '..')
}
function repoRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..', '..'), path.resolve(here, '..', '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'midware'))) return c
  }
  return path.resolve(here, '..')
}
function readSrc(rel) { return fs.readFileSync(path.join(webuiRoot(), rel), 'utf8') }
function readCpp(rel) { return fs.readFileSync(path.join(repoRoot(), rel), 'utf8') }

let passed = 0
let failed = 0
function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) { passed++; console.log(`PASS  ${name}`) }
  else { failed++; console.log(`FAIL  ${name}  => 实际 ${a} / 期望 ${e}`) }
}
function checkTrue(name, actual) { check(name, !!actual, true) }

// ---------- 1. 历史工具行：卡头摘要 / 悬浮正文 / 父子关联键 / 调度标记 ----------
const LOGS = [
  {
    round: 2, ts_ms: 1000, log_type: 'tool', content: '{"subid":9}', status: 'done',
    tool_name: 'agent_invoke', tool_input: '{"title":"分析前端结构","message":"任务书"}',
    tool_ms: 1500, file_changes: '', errormsg: '', seq: 0,
    toolcall_id: 1729, target: '分析前端结构', note: '任务书', is_scheduler: true,
  },
  {
    round: 3, ts_ms: 2000, log_type: 'tool', content: '{}', status: 'done',
    tool_name: 'file_write', tool_input: '{"path":"a.txt"}',
    tool_ms: 10, file_changes: '', errormsg: '', seq: 0,
    toolcall_id: 1730, target: 'a.txt', note: '', is_scheduler: false,
  },
]
const rows = toolLogsToFeedRows(LOGS)
check('历史行数', rows.length, 2)
check('调度工具的卡头摘要 = 后端给的 target（任务标题）', rows[0].summary, '分析前端结构')
check('调度工具的悬浮正文 = 后端给的 note（任务书）', rows[0].note, '任务书')
check('历史行透传 toolcall_id（父子关联键）', rows[0].toolcall_id, 1729)
check('普通工具的卡头摘要 = 它的目标路径', rows[1].summary, 'a.txt')
check('调度标记由后端给（is_scheduler）', isSchedulerTool(rows[0]), true)
check('普通工具不是调度工具', isSchedulerTool(rows[1]), false)

// ---------- 2. 子 Agent 历史：后端回包 → 运行模型条目 ----------
const AGENTS = [
  {
    subid: 9, title: '分析前端结构', runstatus: 2, status_text: 'done', errormsg: '',
    message: '任务书', result_summary: '摘要', file_changes: '', createtime: 1, lastupdate: 2,
    duration_ms: 1000, alert: false,
    parent_toolcall_id: 1729, parent_tool_name: 'agent_invoke',
    parent_message_id: 77, parent_round: 2, message_id: 77,
    rounds: [{
      round_no: 1, think: '思考', content: '子 Agent 的正文', error: '',
      usage: '{"actual":{"context":100},"limits":{"context":1000}}', usage_tokens: 100, performtk: 10,
      usermsg: '输入上下文', systemmsg: '系统提示',
      tools: [{ toolcall_id: 1, tool_name: 'file_read', round_no: 1, target: 'package.json',
                input: '{"path":"package.json"}', output: '{}', status: 'done', errormsg: '', durations_ms: 12 }],
    }],
  },
  {
    subid: 14, title: '被拒绝的', runstatus: 3, status_text: 'failed', errormsg: '已达并发上限(4)',
    message: '任务书', result_summary: '', file_changes: '', createtime: 1, lastupdate: 1,
    duration_ms: 0, alert: true,
    parent_toolcall_id: 0, parent_tool_name: '', parent_message_id: 0, parent_round: 0,
    message_id: 77, rounds: [],
  },
]
const keyOf = (id) => rows.find((r) => r.toolcall_id === id)?.key || ''
const subs = subAgentsFromHistory(AGENTS, keyOf)
// 🔴 2026-11-02 用户报障：刷新后正在跑的子 Agent 在右上角方框里消失。
//    根因 = 父调度调用**还在跑** ⇒ 出参还没落库 ⇒ 认不到父调用 ⇒ 旧口径把它整条丢掉。
//    新口径：**都留着**（认不到父调用时靠「派生出它的父消息行号」判归属）。
check('子 Agent 条目数（认不到父调用的也留着）', Object.keys(subs).length, 2)
check('认不到父调用的子 Agent 没有工具卡落点', subs[14].toolKey, '')
check('带出派生出它的父消息行号（判归属用）', subs[14].messageId, 77)
check('子 Agent 的 subid', subs[9].subid, 9)
check('子 Agent 的标题', subs[9].title, '分析前端结构')
check('子 Agent 的状态', subs[9].status, 'done')
check('子 Agent 挂到那张调度工具卡上', subs[9].toolKey, rows[0].key)
check('子 Agent 的轮次正文', subs[9].rounds[1].text, '子 Agent 的正文')
check('子 Agent 的轮次思考', subs[9].rounds[1].reasoning, '思考')
check('子 Agent 的轮次工具数', subs[9].rounds[1].tools.length, 1)
check('子 Agent 工具行的卡头摘要', subs[9].rounds[1].tools[0].summary, 'package.json')
check('子 Agent 工具行失败态由 status 判定', subs[9].rounds[1].tools[0].ok, true)

// ---------- 3. 回灌：hydrate 后子 Agent 进模型 ----------
let model = initialRunModel('s1')
model = runReducer(model, { type: 'hydrateFeed', sid: 's1', rows: { feed: rows, subs: AGENTS } })
check('回灌后模型里有子 Agent', Object.keys(model.subAgents).length, 2)
check('回灌后子 Agent 挂上工具卡', model.subAgents[9].toolKey, rows[0].key)
check('回灌后子 Agent 的轮次正文在', model.subAgents[9].rounds[1].text, '子 Agent 的正文')

// ---------- 4. 日志页的层级树：子 Agent 挂在派生它的那一轮之下 ----------
const TREE_RAW = {
  messages: [{ id: 77, model_id: 'mimo', message: '画图', summary: '', tasksteps: '',
    result_summary: '', result: '', file_changes: '[]', createtime: 0, lastupdate: 0,
    runstatus: 2, usage_tokens: 100, performtk: 10 }],
  rounds: [{ message_id: 77, round_id: 2, sub_id: 0, rtype: 0, ts_ms: 0, model_id: 'mimo',
    systemmsg: 'sys', usermsg: 'usr', compressed_ctx: '', error: '', think: '思考', content: '正文',
    toolcalls: '', section: '', usage: '{"actual":{"context":100},"limits":{"context":1000}}',
    usage_tokens: 100, performtk: 10 }],
  tools: [
    { message_id: 77, round_id: 2, ts_ms: 0, durations_ms: 5, tool_name: 'agent_invoke',
      input: '{}', output: '{"subid":9}', errormsg: '', status: 'done', is_scheduler: true },
    { message_id: 77, round_id: 2, ts_ms: 0, durations_ms: 3, tool_name: 'shell',
      input: '{}', output: '', errormsg: '命令失败', status: 'error', is_scheduler: false },
  ],
  events: [],
  context_window: 262144,
}
const baseTree = normalizeTree(TREE_RAW)
const nodes = subAgentNodes(AGENTS, baseTree.limit, baseTree.modelLimit)
check('子 Agent 节点数（含挂不上的）', nodes.length, 2)
check('子 Agent 的告警由后端给', nodes[1].alert, true)
check('子 Agent 轮次用独立轮号空间', nodes[0].rounds[0].no, 1)
const tree = attachSubAgents(baseTree, nodes)
check('子 Agent 挂到派生它的那一轮下', tree.messages[0].rounds[0].subs.length, 1)
check('挂上去的是哪个子 Agent', tree.messages[0].rounds[0].subs[0].subid, 9)
check('挂不上的子 Agent 进「未挂载」组', tree.orphans.length, 1)
check('未挂载的是哪个子 Agent', tree.orphans[0].subid, 14)
check('子 Agent 的上下文占用（后端给的 usage 原文）', tree.messages[0].rounds[0].subs[0].rounds[0].ctx.known, true)
check('子 Agent 轮次的占用百分比', tree.messages[0].rounds[0].subs[0].rounds[0].ctx.ratio, 0.1)

// ---------- 5. 两个过滤器 ----------
const stats = treeStats(tree)
check('统计里的子 Agent 总数', stats.subTotal, 2)
check('统计里的子 Agent 告警数', stats.subAlerts, 1)
const onlyAlert = filterTree(tree, 'alert')
check('只看告警：保留有失败工具的轮次', onlyAlert.messages[0].rounds.length, 1)
check('只看告警：轮内只留失败工具组', onlyAlert.messages[0].rounds[0].tools.length, 1)
check('只看告警：主会话明细行不保留', onlyAlert.messages[0].rounds[0].details.length, 0)
const onlySub = filterTree(tree, 'sub')
check('只看子 Agent：保留有子 Agent 的轮次', onlySub.messages[0].rounds.length, 1)
check('只看子 Agent：主会话工具行不保留', onlySub.messages[0].rounds[0].tools.length, 0)
check('只看子 Agent：子 Agent 区块保留', onlySub.messages[0].rounds[0].subs.length, 1)

// ---------- 6. 前后端静态契约 ----------
const bridgeSub = readCpp('src/midware/project/project_bridge_subagent.cpp')
checkTrue('后端命令存在（load_session_subagents）', /cmdLoadSessionSubagents/.test(bridgeSub))
checkTrue('回包带 agents（子 Agent 数组）', /"agents"/.test(bridgeSub))
checkTrue('回包带 parent_toolcall_id（谁派生了它）', /"parent_toolcall_id"/.test(bridgeSub))
checkTrue('回包带 parent_round（挂在哪一轮下）', /"parent_round"/.test(bridgeSub))
checkTrue('回包带 alert（告警判定在后端）', /"alert"/.test(bridgeSub))
checkTrue('回包带 runstatus（数字状态）', /"runstatus"/.test(bridgeSub))
checkTrue('回包带 status_text（状态词）', /"status_text"/.test(bridgeSub))
checkTrue('回包带 usage（上下文占用的原文）', /"usage"/.test(bridgeSub))
checkTrue('回包带 systemmsg / usermsg（输入上下文与系统提示）',
  /"systemmsg"/.test(bridgeSub) && /"usermsg"/.test(bridgeSub))
checkTrue('回包带 rounds（逐轮）', /"rounds"/.test(bridgeSub))
checkTrue('回包带 tools（该轮工具调用）', /"tools"/.test(bridgeSub))

// 认领逻辑已抽到 src/midware/_util/subagent_link.{h,cpp}（可单测）⇒ 契约查那里。
const subLink = readCpp('src/midware/_util/subagent_link.cpp')
checkTrue('出参里的 subid / subids 都能识别（通用规则，不写死工具名）',
  /get\("subid"\)/.test(subLink) && /get\("subids"\)/.test(subLink))
checkTrue('认领只认声明了 spawns_subagent 的工具（查询类工具不认领）',
  /toolSpawnsSubagent/.test(subLink))
checkTrue('父子关联逻辑抽在独立模块（midware 桥只做回包拼装）',
  /parentCallOf/.test(subLink) && /parentCallOf/.test(bridgeSub))

const toolDef = readCpp('src/agent/infra/entity/tool_def.h')
checkTrue('ToolDef 声明 spawns_subagent（派生类工具自己声明）', /spawns_subagent/.test(toolDef))

const subTools = readCpp('src/agent/product/subagent/sub_agent_tools.cpp')
checkTrue('agent_invoke 声明 spawns_subagent', /"agent_invoke"[\s\S]{0,900}true\}/.test(subTools))
checkTrue('agent_spawn 声明 spawns_subagent', /"agent_spawn"[\s\S]{0,900}true\}/.test(subTools))
checkTrue('agent_invoke 的卡头字段 = title', /"agent_invoke"[\s\S]{0,900}"title", "message"/.test(subTools))
checkTrue('agent_spawn 的卡头字段 = tasks[0].title', /"agent_spawn"[\s\S]{0,900}"tasks\[0\]\.title"/.test(subTools))

const toolMeta = readCpp('src/midware/_util/tool_meta.cpp')
checkTrue('卡头摘要按 ToolDef 的 target_path 取', /target_path/.test(toolMeta))
checkTrue('悬浮正文按 ToolDef 的 note_path 取', /note_path/.test(toolMeta))
checkTrue('midware 侧能读到 spawns_subagent', /toolSpawnsSubagent/.test(toolMeta))

const bridgeSess = readCpp('src/midware/project/project_bridge_session.cpp')
checkTrue('历史工具行回包带 target（卡头摘要）', /"target"/.test(bridgeSess))
checkTrue('历史工具行回包带 note（悬浮正文）', /"note"/.test(bridgeSess))
checkTrue('历史工具行回包带 toolcall_id', /"toolcall_id"/.test(bridgeSess))
checkTrue('历史工具行回包带 is_scheduler（调度标记）', /"is_scheduler"/.test(bridgeSess))

const wire = readCpp('src/uipc/ui_event_wire.h')
checkTrue('tool 事件带 sched（实时路径的调度标记）', /kFSched/.test(wire))
const encode = readCpp('src/uipc/ui_event_encode.h')
checkTrue('tool 事件把 sched 编进线格式', /kFSched/.test(encode))

const card = readSrc('src/components/zone/col/ToolCard.jsx')
checkTrue('调度工具卡隐藏「入参」与返回 JSON', /hideDetails/.test(card))
const subAgentsJs = readSrc('src/lib/subAgents.js')
checkTrue('前端不再硬编码调度工具名（数据驱动）',
  !/agent_invoke/.test(subAgentsJs) && !/SCHEDULER_TOOLS/.test(subAgentsJs))

// ---------- 7. 跨源去重后子 Agent 仍挂在调度卡上（回归：按标签去重曾把 toolcall_id 一起丢掉）----------
const TAG = 'a1b2c3d4e5f6'
const histTagged = toolLogsToFeedRows([
  {
    round: 2, ts_ms: 1000, log_type: 'tool', content: '{"subid":9}', status: 'done',
    tool_name: 'agent_invoke', tool_input: '{"title":"分析前端结构"}', tool_ms: 1500,
    file_changes: '', errormsg: '', toolcall_id: 1729, target: '分析前端结构', note: '',
    is_scheduler: true, tag: TAG,
  },
])
let m2 = initialRunModel('s2')
m2 = runReducer(m2, {
  type: 'ev',
  ev: { t: 'tool', a: 'agent_invoke', r: 2, i: 7, tag: TAG, ok: true, ms: 1500, sched: true, p: [] },
})
check('实时行键 = 标签', m2.feed[0].key, 't' + TAG)
m2 = runReducer(m2, { type: 'hydrateFeed', sid: 's2', rows: { feed: histTagged, subs: AGENTS } })
check('同一次调用只出一张卡', m2.feed.length, 1)
check('留下的是实时行（带 running→完成 的状态迁移）', m2.feed[0].key, 't' + TAG)
check('去重后子 Agent 仍挂在那张卡上', (m2.subAgents[9] || {}).toolKey, 't' + TAG)
check('去重后子 Agent 的轮次正文还在', (m2.subAgents[9] || {}).rounds[1].text, '子 Agent 的正文')

// ---------- 结果 ----------
console.log(`\n${'='.repeat(50)}`)
console.log(`PASS ${passed} / ${passed + failed}`)
if (failed) process.exit(1)
console.log('ALL PASS')
