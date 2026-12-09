// subAgents.js —— 子 Agent 实时流的模型与派生（主会话的工具卡靠它画子 Agent 的对话）。
// 数据源 = uipc 的 subagent 事件（后端把子会话的事件转发到**父会话**通道，见 src/uipc/ui_event_wire.h）。
import { fmtMs } from './logclassify'
import { pushChunk } from './chunkText'

// 这张工具卡是不是调度工具（会派生子 Agent）—— **后端出值**（工具自己在 ToolDef 里声明 spawns_subagent）。
// 🔴 不在前端写死工具名：新增一个派生工具时前端不该跟着改。
// 参数：row = 工具行（实时来自 tool 事件的 sched，历史来自 load_session_logs 的 is_scheduler）。
export function isSchedulerTool(row) {
  if (!row) return false
  if (row.is_scheduler === true) return true
  return row.sched === true
}

// 子 Agent 是否**还在跑**：status 为空 = 还没收到 done 事件（后端只在收口时发 done）。
// 🔴 口径真源 = src/agent/product/subagent/sub_agent_types.h 的 runStatusText：
//    created / running / done / failed / interrupted。
export function isRunningAgent(sa) {
  const s = String((sa && sa.status) || '')
  return s === '' || s === 'created' || s === 'running'
}

// 当前这一轮（= **最新一条用户消息**对应的助手内容）覆盖的轮号集合。
// 🔴 取「最后一条 user 消息之后**全部**助手消息」的并集：刷新后接管在跑的那一轮会另起占位助手消息，
//    只取第一条会漏掉它 ⇒ 运行中的子 Agent 被误过滤（右上角方框消失）。参数：messages = 消息数组。
export function currentTurnRounds(messages) {
  const list = Array.isArray(messages) ? messages : []
  let i = list.length - 1
  while (i >= 0 && list[i] && list[i].role !== 'user') i -= 1
  if (i < 0) return new Set()
  const set = new Set()
  for (const m of list.slice(i + 1)) {
    if (!m || m.role !== 'assistant') continue
    for (const b of (m.rounds) || []) set.add(Number(b.round) || 0)
  }
  return set
}

// 当前这一轮的**助手消息行号**（= messagelist.id）—— 库里那条助手消息才带行号，
// 刷新后接管的占位消息没有 ⇒ 0（0 = 改走轮号判定）。
// 参数：messages = 对话区消息数组。返回：消息行号（0 = 没有）。
export function currentTurnMessageId(messages) {
  const list = Array.isArray(messages) ? messages : []
  let i = list.length - 1
  while (i >= 0 && list[i] && list[i].role !== 'user') i -= 1
  if (i < 0) return 0
  for (const m of list.slice(i + 1)) {
    if (!m || m.role !== 'assistant') continue
    const id = Number(m.dbId) || 0
    if (id > 0) return id
  }
  return 0
}

// 只保留「当前最新一轮（当前 msg_id）」的子 Agent —— **已结束的旧轮不显示**。
// 判定：① 带父消息行号（后端给的）⇒ 与当前轮助手消息行号一致即命中（**不依赖轮号** ⇒ 正在跑的那一轮也认得出）；
//   ② 无行号 ⇒ 按父轮号落在当前轮轮号集合里；③ 都没有 ⇒ 只有还在跑的才显示。参数：subAgents/messages/feed。
export function subAgentsOfCurrentTurn(subAgents, messages, feed) {
  const map = subAgents && typeof subAgents === 'object' ? subAgents : {}
  const msgId = currentTurnMessageId(messages)
  const rounds = currentTurnRounds(messages)
  const byKey = new Map()
  for (const r of feed || []) if (r && r.key) byKey.set(r.key, Number(r.round) || 0)
  const out = {}
  for (const key of Object.keys(map)) {
    const sa = map[key]
    if (!sa) continue
    const mid = Number(sa.messageId) || 0
    if (mid > 0 && msgId > 0) {
      if (mid === msgId) out[key] = sa
      continue
    }
    if (!rounds.size) continue
    const r = byKey.get(String(sa.toolKey || '')) || 0
    if (r > 0) {
      if (rounds.has(r)) out[key] = sa
      continue
    }
    if (isRunningAgent(sa)) out[key] = sa
  }
  return out
}

// 找出挂在某张工具卡上的子 Agent（按 toolKey 归拢；一个 agent_spawn 卡可有多个）。
// 参数：subAgents = { [subid]: sub }；toolKey = 工具卡键。
export function subAgentsOf(subAgents, toolKey) {
  const map = subAgents && typeof subAgents === 'object' ? subAgents : {}
  const out = []
  for (const key of Object.keys(map)) {
    const sa = map[key]
    if (sa && sa.toolKey === toolKey) out.push(sa)
  }
  out.sort((a, b) => (Number(a.subid) || 0) - (Number(b.subid) || 0))
  return out
}

// 这张工具卡上挂着的子 Agent（工具行 → 子 Agent 数组）。
// 🔴 判据是**数据**（卡上有没有挂着子 Agent），不是 spawns_subagent 标志（那只说「会不会派生」）。
// 参数：subAgents = 子 Agent 字典；row = 工具行（取它的 key）。返回：子 Agent 数组。
export function subsOfCard(subAgents, row) {
  return subAgentsOf(subAgents, String((row && row.key) || ''))
}

// 子 Agent 集合 ⇒ 徽标三项真值（轮数 / 合计 token / 加权平均输出速度）。
// 参数：subs = 子 Agent 条目数组（subAgentsOf 的结果）。返回 { rounds, tokens, tps }。
export function subStatOf(subs) {
  const list = Array.isArray(subs) ? subs : []
  let rounds = 0
  let tokens = 0
  let weighted = 0
  let weight = 0
  for (const sa of list) {
    const rs = Object.values((sa && sa.rounds) || {})
    rounds += rs.length
    for (const r of rs) {
      const tk = Number(r.tokens) || 0
      const tp = Number(r.tps) || 0
      tokens += tk
      if (tk > 0 && tp > 0) {
        weighted += tp * tk
        weight += tk
      }
    }
  }
  return { rounds, tokens, tps: weight > 0 ? weighted / weight : 0 }
}

// 历史子 Agent 与实时子 Agent 的轮次合并：实时优先，实时缺 token/速度时保留历史值。
// 参数：hist = 历史轮次字典；live = 实时轮次字典。返回：合并后的轮次字典。
export function mergeSubAgentRounds(hist, live) {
  const out = { ...(hist || {}) }
  for (const k of Object.keys(live || {})) {
    const h = out[k]
    const l = live[k]
    if (!h) {
      out[k] = l
      continue
    }
    const r = { ...h, ...l }
    if (!Number(l.tokens) && Number(h.tokens)) r.tokens = Number(h.tokens)
    if (!Number(l.tps) && Number(h.tps)) r.tps = Number(h.tps)
    out[k] = r
  }
  return out
}

// 子 Agent 的对话 ⇒ 公共组件 ConvTimeline 需要的形状（消息 + 按轮分组的工具卡）。
// 参数：sa = 子 Agent 条目。返回 { messages, cards }。
export function subTimelineOf(sa) {
  if (!sa) return { messages: [], cards: new Map() }
  const rounds = Object.values(sa.rounds || {})
    .map((r) => ({ ...r, tools: Array.isArray(r.tools) ? r.tools : [] }))
    .sort((a, b) => (Number(a.round) || 0) - (Number(b.round) || 0))
  const cards = new Map()
  for (const r of rounds) {
    if (!r.tools.length) continue
    cards.set(Number(r.round) || 0, r.tools)
  }
  const messages = rounds.length
    ? [{ id: `sub-${sa.subid}`, role: 'assistant', time: '', rounds }]
    : []
  return { messages, cards }
}

// 子 Agent 的工具事件 ⇒ 工具卡的一行（形状与 lib/logclassify 的 feed 行一致）。
// 参数：ev = subagent 事件；subid = 子 Agent id；rno = 轮号；idx = 该轮内第几个工具（0 基）。
function subToolRow(ev, subid, rno, idx) {
  return {
    key: `s${subid}-${rno}-${idx}`,
    group: '子 Agent',
    name: String(ev.a || '?'),
    icon: ev.ok === false ? 'err' : 'ok',
    ok: ev.ok !== false,
    running: false,
    round: rno,
    step: idx + 1,
    delta: '',
    plus: '',
    minus: '',
    summary: String(ev.target || ''),
    target: String(ev.target || ''),
    ms: '',
    out: String(ev.out || ''),
    err: String(ev.err || ''),
    params: [],
  }
}

// 把一条 subagent 事件并进已有的子 Agent 条目（不可变更新）。
// 参数：prev = 已有条目（可空）；ev = subagent 事件。返回新条目。
export function mergeSubAgentEvent(prev, ev) {
  const base = prev || {
    subid: Number(ev.sub) || 0,
    title: '',
    status: '',
    toolKey: '',
    round: 0,
    rounds: {},
  }
  const kind = String(ev.skind || '')
  if (kind === 'begin') {
    return { ...base, title: String(ev.text || base.title || '') }
  }
  if (kind === 'done') {
    return { ...base, status: String(ev.state || '') }
  }
  const rno = Number(ev.sr) || 0
  const prevRound = base.rounds[rno] || { round: rno, text: '', reasoning: '', live: false, tools: [] }
  let round = prevRound
  if (kind === 'round_begin') {
    round = { ...prevRound, live: true }
  } else if (kind === 'round_end') {
    // 轮结束：协议带该轮 token（stk）与输出速度（stp）；缺值时保留已有值。
    const tk = Number(ev.stk) || 0
    const tp = Number(ev.stp) || 0
    round = { ...prevRound, live: false }
    if (tk > 0) round.tokens = tk
    if (tp > 0) round.tps = tp
  } else if (kind === 'content') {
    // 分块追加（lib/chunkText.js）：与主会话同口径 ⇒ 流式期不再每次拼巨串。
    round = { ...prevRound, text: pushChunk(prevRound.text, String(ev.text || '')) }
  } else if (kind === 'reasoning') {
    round = { ...prevRound, reasoning: pushChunk(prevRound.reasoning, String(ev.text || '')) }
  } else if (kind === 'tool') {
    const row = subToolRow(ev, base.subid, rno, prevRound.tools.length)
    round = { ...prevRound, tools: [...prevRound.tools, row] }
  }
  return {
    ...base,
    round: rno > base.round ? rno : base.round,
    rounds: { ...base.rounds, [rno]: round },
  }
}

// 工具卡的 (轮号, 步号) ⇒ 工具卡键（与 lib/logclassify 的 key 口径一致）。
// 参数：feed = 工具行数组；round = 父会话轮号；step = 步号。返回键（找不到 ⇒ 空串）。
export function toolKeyOf(feed, round, step) {
  const list = Array.isArray(feed) ? feed : []
  for (const row of list) {
    if (Number(row && row.round) === Number(round) && Number(row && row.step) === Number(step)) {
      return String(row.key || '')
    }
  }
  return ''
}

// ---- 历史路径（后端 load_session_subagents 回包）⇒ 与实时路径同形状 ----

// 历史子 Agent 的一次工具调用 → 工具卡的一行（字段与实时路径逐项对齐）。
// 参数：t = 后端回包里的工具调用；rno = 轮号；idx = 该轮内序号。返回：工具行。
function subToolRowFromHistory(t, rno, idx) {
  const failed = String(t.status || '') === 'error'
  return {
    key: `sh${rno}-${idx}`,
    group: '子 Agent',
    name: String(t.tool_name || '?'),
    icon: failed ? 'err' : 'ok',
    ok: !failed,
    running: false,
    round: rno,
    step: idx + 1,
    delta: '',
    plus: '',
    minus: '',
    summary: String(t.target || ''),
    target: String(t.target || ''),
    ms: fmtMs(Number(t.durations_ms) || 0),
    out: String(t.output || ''),
    err: String(t.errormsg || ''),
    params: t.input ? [String(t.input)] : [],
  }
}

// 历史轮次数组 ⇒ 运行模型的 rounds 字典（{ 轮号: { round, text, reasoning, live, tools } }）。
// 参数：list = 后端回包里的轮次数组。返回：rounds 字典。
function roundsFromHistory(list) {
  const rounds = {}
  for (const r of list || []) {
    const no = Number(r.round_no) || 0
    const tools = (r.tools || []).map((t, i) => subToolRowFromHistory(t, no, i))
    rounds[no] = {
      round: no,
      text: String(r.content || ''),
      reasoning: String(r.think || ''),
      live: false,
      tools,
      tokens: Number(r.usage_tokens) || 0,
      tps: Number(r.performtk) || 0,
    }
  }
  return rounds
}

// 用库里的终态覆盖实时条目的 status（**只改状态，不动 rounds / toolKey**）。
// 🔴 中断时子 Agent 的 done 事件可能没送到前端 ⇒ 实时条目停在「running」⇒ 界面显示
//    「还在激活」，而库里那一份已是终态。只覆盖**已存在**的实时条目（不新建孤儿条目）。
export function mergeSubAgentStatus(live, agents) {
  const cur = live && typeof live === 'object' ? live : {}
  if (!Array.isArray(agents) || !agents.length) return cur
  let changed = false
  const out = { ...cur }
  for (const a of agents) {
    const subid = Number(a && a.subid) || 0
    if (!subid) continue
    const prev = out[subid]
    if (!prev) continue
    const st = String((a && a.status_text) || '')
    if (!st || st === prev.status) continue
    out[subid] = { ...prev, status: st, alert: a.alert === true }
    changed = true
  }
  return changed ? out : cur
}

// 后端回的子 Agent 列表 ⇒ 运行模型的 subAgents 条目（{ [subid]: 条目 }）。
// 🔴 认不到父调用（父调度工具**还在跑** ⇒ 出参还没落库）也要留着：它带 messageId ⇒ 右上角方框仍能显示它；
//   父调用收口后再回灌一次，toolKey 就补上了。参数：agents = 后端回包；keyOf = toolcall_id ⇒ 工具卡键。
export function subAgentsFromHistory(agents, keyOf) {
  const out = {}
  for (const a of agents || []) {
    const subid = Number(a.subid) || 0
    if (!subid) continue
    const toolKey = keyOf(Number(a.parent_toolcall_id) || 0)
    out[subid] = {
      subid,
      title: String(a.title || ''),
      status: String(a.status_text || ''),
      alert: a.alert === true,
      toolKey,
      // 派生出它的父消息行号（后端给）⇒ 判定「属于当前这一轮」用。
      messageId: Number(a.message_id) || 0,
      rounds: roundsFromHistory(a.rounds),
    }
  }
  return out
}
