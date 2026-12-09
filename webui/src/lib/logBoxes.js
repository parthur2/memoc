// logBoxes.js —— 日志页「方框区」的行模型与色阶归一（纯函数；node 侧可单测，不依赖 React）。
// 数据源 = 后端 load_session_msgdetail 回包（归属 / token 合计 / 告警都已在后端算好）⇒ 本文件只做「组内归一分档 + 序号 + 标题」。
// 色阶分组（用户 2026-10-29 拍板）：① 子 Agent 之间互比；② 全部轮次之间互比；③ 主方框单算（共 5 档，浅 → 深）。
import { fmtTokens, parseCompress } from './roundUsage.js'

export const BOX_LEVELS = 5

// 圈号 ①…⑳（超过 20 个用 (n) 兜底 —— 不编序号，也不换别的符号）。
const CIRCLED = ['①', '②', '③', '④', '⑤', '⑥', '⑦', '⑧', '⑨', '⑩',
  '⑪', '⑫', '⑬', '⑭', '⑮', '⑯', '⑰', '⑱', '⑲', '⑳']

// 序号 → 圈号（1 起；非法值 → 空串）。
export function circledNo(n) {
  const i = Math.floor(Number(n) || 0)
  if (i < 1) return ''
  return i <= CIRCLED.length ? CIRCLED[i - 1] : `(${i})`
}

// 组内归一：一组 token 数 → 1..5 档（组内互比；整组都是 0 ⇒ 全 1 档）。
// 参数：tokens = token 数数组。返回：与入参等长的档位数组（1..5）。
export function levelize(tokens) {
  const list = (tokens || []).map((t) => Math.max(0, Number(t) || 0))
  const max = list.reduce((a, b) => (b > a ? b : a), 0)
  if (max <= 0) return list.map(() => 1)
  return list.map((t) => {
    const lv = Math.ceil((t / max) * BOX_LEVELS)
    return lv < 1 ? 1 : (lv > BOX_LEVELS ? BOX_LEVELS : lv)
  })
}

// 方框里的标题：连续空白压成单个空格；**不截断**（超宽由 CSS 换行，完整文本进 title）。
export function boxTitle(s) {
  return String(s == null ? '' : s).replace(/\s+/g, ' ').trim()
}

// 一轮的短标题：正文 > 思考 > 错误（都没有 ⇒ 空串 ⇒ 界面显示占位文案）。
export function roundTitle(r) {
  return boxTitle(r && r.content) || boxTitle(r && r.think) || boxTitle(r && r.error)
}

// 一个轮次方框的 key（主会话 = m_rN；子 Agent = a<subid>_rN ⇒ 两套轮号空间不撞）。
// 🔴 **压缩标签行（rtype=1）与所属普通轮同轮号**（同一次压缩事件）⇒ key 必须**带 rtype 区分**，
//    否则两个方框 key 相同 ⇒ React 按 key 去重 ⇒ 渲染出来少一个（实测少一个方框）。
function roundKey(r, agent) {
  const no = Number(r && r.round_no) || 0
  const base = agent ? `a${Number(agent.subid) || 0}_r${no}` : `m_r${no}`
  return Number(r && r.rtype) === 1 ? base + '_c' : base
}

// 压缩标签行（roundlist.rtype=1）的标题：与日志页那条分隔行**同一口径**（占比 → 占比）。
// 没有 compress 段 / 缺数字 ⇒ 只说「压缩上下文」，**不编数**。
function compressTitle(r) {
  const c = parseCompress(r && r.usage)
  if (!c || !c.known) return '压缩上下文'
  // 🔴 material_pct / summary_pct **已是百分数**（25.6 = 25.6%）⇒ 不要再除 100。
  const pct = (v) => (v > 0 ? `${v.toFixed(1)}%` : '?')
  return `压缩上下文 ${pct(c.materialPct)} -> ${pct(c.summaryPct)}`
}

// 失败成本 → 提示文案（烧了多少才失败：token / 耗时 / 失败轮次）。
// 参数：cost = 后端给的失败成本（没有 ⇒ 空串）。
export function costText(cost) {
  if (!cost) return ''
  const parts = [`失败烧掉 ${fmtTokens(cost.usage_tokens || 0)} token`]
  const ms = Number(cost.duration_ms) || 0
  if (ms > 0) parts.push(`${Math.round(ms / 1000)} 秒`)
  const failed = Number(cost.failed_rounds) || 0
  if (failed > 0) parts.push(`${failed} 轮失败`)
  return parts.join(' · ')
}

// 方框的 hover 提示：序号 · 标题 · token 数 · 告警条数（15px 方块里放不下 ⇒ 全进提示）。
// 参数：box = 方框模型。返回：提示文本（空方框 ⇒ 空串）。
export function boxTip(box) {
  if (!box) return ''
  const parts = []
  if (box.no) parts.push(String(box.no))
  if (box.title) parts.push(String(box.title))
  // 🔴 压缩标签行没有「本轮 token」口径（它是压缩**事件**不是一轮执行）⇒ 不报 token 数。
  if (box.kind !== 'compress') parts.push(`${fmtTokens(box.tokens)} token`)
  if (box.kind === 'main' && box.subTokens > 0) {
    parts.push(`主 ${fmtTokens(box.mainTokens)} + 子 ${fmtTokens(box.subTokens)}`)
  }
  if (box.alert) parts.push(`告警 ${box.alertCount || 1} 条`)
  if (box.cost) parts.push(costText(box.cost))
  return parts.join(' · ')
}

// 一个方框（主 / 子 Agent / 轮次）—— 字段名与界面一一对应。
// kind = main | sub | round | compress；no = 框顶的序号（主 / rN / srN / cN / 圈号）；level = 色阶 1..5。
function makeBox(o) {
  return {
    key: o.key,
    kind: o.kind,
    no: o.no,
    owner: o.owner || o.kind,
    subid: o.subid || 0,
    roundNo: o.roundNo || 0,
    title: o.title || '',
    tokens: o.tokens || 0,
    mainTokens: o.mainTokens || 0,
    subTokens: o.subTokens || 0,
    cost: o.cost || null,
    level: o.level || 1,
    alert: o.alert === true,
    alertCount: o.alertCount || 0,
    raw: o.raw || null,
  }
}

// 全部轮次（主会话轮 + 各子 Agent 的轮）⇒ 一把尺子（组内归一）。
// 🔴 **压缩标签行（rtype=1）不参与色阶归一**：它与所属普通轮同轮号 ⇒ ①它没有「本轮 token」口径；
//    ②算进去会让 key 与普通轮撞（同 round_no）⇒ 互相覆盖档位 ⇒ 普通轮的深浅被改掉。
function roundLevelsOf(mainRounds, agents) {
  const flat = []
  for (const r of mainRounds) {
    if (Number(r && r.rtype) === 1) continue
    flat.push({ r, agent: null })
  }
  for (const a of agents) {
    for (const r of (a.rounds || [])) {
      if (Number(r && r.rtype) === 1) continue
      flat.push({ r, agent: a })
    }
  }
  const levels = levelize(flat.map((x) => Number(x.r.usage_tokens) || 0))
  const byKey = new Map()
  let i = 0
  for (const x of flat) byKey.set(roundKey(x.r, x.agent), levels[i++] || 1)
  return byKey
}

// 一个轮次 → 轮次方框。
// 🔴 **压缩标签行**（roundlist.rtype=1）⇒ 画**灰色方框**（kind='compress'），与普通轮的绿方框区分。
function roundBox(r, agent, level) {
  const no = Number(r.round_no) || 0
  const isCompress = Number(r.rtype) === 1
  return makeBox({
    key: roundKey(r, agent),
    kind: isCompress ? 'compress' : 'round',
    no: isCompress ? (agent ? `sc${no}` : `c${no}`) : (agent ? `sr${no}` : `r${no}`),
    owner: agent ? 'agent' : 'main',
    subid: agent ? Number(agent.subid) || 0 : 0,
    roundNo: no,
    title: isCompress ? compressTitle(r) : roundTitle(r),
    tokens: Number(r.usage_tokens) || 0,
    level,
    alert: r.alert === true,
    alertCount: Number(r.alert_count) || 0,
    raw: r,
  })
}

// 一个子 Agent → 子 Agent 方框（序号用圈号；token 合计取后端给的值）。
// 参数：a = 子 Agent；seq = 消息内序号（1 起）；level = 色阶档。返回：方框。
function agentBox(a, seq, level) {
  return {
    ...makeBox({
      key: `a${Number(a.subid) || 0}`,
      kind: 'sub',
      no: circledNo(seq),
      owner: 'sub',
      subid: Number(a.subid) || 0,
      title: boxTitle(a.title),
      tokens: Number(a.usage_tokens) || 0,
      cost: a.cost || null,
      level,
      alert: a.alert === true,
      alertCount: Number(a.alert_count) || 0,
      raw: a,
    }),
    seq,
  }
}

// 后端回包 → 方框区模型。
// 参数：detail = load_session_msgdetail 回包（{ message, rounds[], agents[] }）。
// 返回：{ message, agents[], rounds[] }；message 是主方框，agents[i].rounds 是该子 Agent 的轮次方框。
export function buildBoxes(detail) {
  const d = detail || {}
  const msg = d.message || {}
  const agents = Array.isArray(d.agents) ? d.agents : []
  const mainRounds = Array.isArray(d.rounds) ? d.rounds : []

  const levels = roundLevelsOf(mainRounds, agents)
  const agentLevels = levelize(agents.map((a) => Number(a.usage_tokens) || 0))
  // 压缩标签行**固定最浅档**（灰色一档）：它不是「一轮执行」⇒ 不参与 token 深浅。
  const levelOf = (r, agent) => (Number(r && r.rtype) === 1 ? 1 : (levels.get(roundKey(r, agent)) || 1))
  const rounds = mainRounds.map((r) => roundBox(r, null, levelOf(r, null)))
  const agentBoxes = agents.map((a, ai) => ({
    ...agentBox(a, Number(a.seq) || (ai + 1), agentLevels[ai] || 1),
    rounds: (a.rounds || []).map((r) => roundBox(r, a, levelOf(r, a))),
  }))

  const mainTokens = Number(msg.usage_tokens) || 0
  const message = makeBox({
    key: `m${Number(msg.msg_id) || 0}`,
    kind: 'main',
    no: '主',
    owner: 'main',
    title: boxTitle(msg.title),
    tokens: mainTokens,
    mainTokens: Number(msg.usage_main) || 0,
    subTokens: Number(msg.usage_sub) || 0,
    // 主方框单算：有 token 就是最深档，没有就是最浅档（不与子 Agent / 轮次比）。
    level: mainTokens > 0 ? BOX_LEVELS : 1,
    alert: msg.alert === true,
    alertCount: Number(msg.alert_count) || 0,
    raw: msg,
  })

  return { message, agents: agentBoxes, rounds }
}

// 一条消息的统计（左栏那一行：N 轮 · M 子 Agent · K 告警 · 失败烧掉多少）。
// 参数：m = 归一后的消息节点（runmodel.logTreeOf 的元素）。返回：{ rounds, agents, alerts, failedTokens }。
export function messageStats(m) {
  const rounds = (m && m.rounds) || []
  let agents = 0
  let alerts = 0
  for (const r of rounds) {
    const subs = r.subs || []
    agents += subs.length
    for (const s of subs) if (s.alert) alerts += 1
    for (const g of (r.tools || [])) if (!g.ok) alerts += 1
    const err = (r.details || []).find((d) => d.type === 'error' && d.len > 0)
    if (err) alerts += 1
  }
  return { rounds: rounds.length, agents, alerts, failedTokens: Number(m && m.failedTokens) || 0 }
}
