// logTree.js —— Z2「日志」页层级视图的行模型（纯函数；node 侧可单测，不依赖 React）。
// 树结构 = 库里本来就有的三级结构，日志页之前把它们拍平成一张表 ⇒ 看不出父子关系：
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { parseUsage, parseCompress, contextUsage, fmtTokens, fmtPct } from './roundUsage'

// 轮内明细的类型元数据：label = 界面名，col = 数据库列名（界面上直接标出来，便于排查）。
// emptyText = 该项为空时显示的占位文案（只有压缩上下文需要——它要**始终可见**）。
export const DETAIL_TYPES = {
  error: { label: '错误', col: 'error', icon: 'err' },
  system: { label: '系统提示', col: 'systemmsg', icon: 'settings' },
  user: { label: '输入上下文', col: 'usermsg', icon: 'msg' },
  compressed: { label: '压缩上下文', col: 'compressed_ctx', icon: 'msg', emptyText: '（本轮未触发压缩）' },
  think: { label: '思考', col: 'think', icon: 'brain' },
  content: { label: '正文', col: 'content', icon: 'file' },
  tool: { label: '工具', col: 'toolcalls', icon: 'terminal' },
  section: { label: '章节', col: 'section', icon: 'steps' },
  event: { label: '运行事件', col: 'oplogs', icon: 'clock' },
  // 子 Agent 专用的三项（库列在 subagentlist 上；主会话没有 ⇒ 不出现在主会话轮次里）。
  message: { label: '任务书', col: 'subagentlist.message', icon: 'msg' },
  result: { label: '结果摘要', col: 'subagentlist.result_summary', icon: 'file' },
  file: { label: '文件变更', col: 'subagentlist.file_changes', icon: 'steps' },
}

// 占用配色的分档：绿 → 黄 → 红（与对话区轮次徽标同色系）。
export function ctxLevel(ratio, known) {
  if (!known) return 'na'
  if (ratio >= 0.8) return 'high'
  if (ratio >= 0.5) return 'mid'
  return ''
}

// 上下文占用的**上限**三级兜底：
//   ① 本轮 usage.limits.context（模型配置快照，最准）
//   都没有 ⇒ 上限未知 ⇒ 百分比显示「—」（**不编数**）。
export function sessionLimitOf(rounds) {
  //   ② 同会话其它轮的 limits.context（同模型同上限，老轮次借用）
  //   ③ 模型库 models.context_window（由调用方传入）
  for (const r of rounds || []) {
    const u = parseUsage(r && r.usage)
    const lim = u && u.limits ? Number(u.limits.context) : 0
    if (lim > 0) return lim
  }
  return 0
}

// 一轮的上下文占用：实际占用 = usage.actual.context（缺则 roundlist.usage_tokens），
// 🔴 roundlist.usage_tokens 与 usage.actual.context 同源（都是 total = 输入+输出），
//    实测逐条相等 ⇒ 老轮次没有 usage JSON 也拿得到实际占用，只差分母。
export function roundCtx(round, fallbackLimit, modelLimit) {
  // 上限三级兜底：① 本轮 usage.limits.context → ② 同会话其它轮 → ③ 模型库 context_window。
  // limitSource 标明上限的出处：own（本轮快照）/ session（同会话借）/ model（模型库借）。
  const u = parseUsage(round && round.usage)
  const c = contextUsage(u)
  const used = c.used || Number(round && round.usage_tokens) || 0
  const own = c.limit || 0
  const sess = Number(fallbackLimit) || 0
  const mod = Number(modelLimit) || 0
  const limit = own || sess || mod
  return {
    used,
    limit,
    ratio: limit > 0 ? used / limit : 0,
    known: limit > 0,
    // borrowed = 上限不是本轮快照（借来的）⇒ 界面上要标出来，不能让人当本轮真值。
    borrowed: !own && limit > 0,
    source: own ? 'own' : (sess ? 'session' : (mod ? 'model' : '')),
  }
}

// 工具是否成功（toolcalls.status 落在 done / ok 上算成功）。
export function toolOk(t) {
  const s = String((t && t.status) || '').toLowerCase()
  return s === 'done' || s === 'ok' || s === 'success' || s === ''
}

// 连续**同因**失败聚合：真实数据里出现过「5 次 file_edit 全部 invalid path: path empty」
//   ⇒ 逐行铺开全是重复噪音 ⇒ 折成一行（file_edit ×5），展开才看逐条。
//   只合并**连续**且失败原因完全相同的（成功行不合并，避免把不同调用糊成一条）。
export function groupTools(tools) {
  const out = []
  for (const t of tools || []) {
    const ok = toolOk(t)
    const sig = `${t.tool_name}|${ok ? 'ok' : 'err'}|${t.errormsg || ''}`
    const last = out[out.length - 1]
    if (!ok && last && !last.ok && last.sig === sig) {
      last.items.push(t)
      continue
    }
    out.push({ sig, ok, items: [t] })
  }
  return out.map((g, i) => ({
    key: `tg${i}`,
    name: g.items[0].tool_name,
    count: g.items.length,
    ok: g.ok,
    err: g.items[0].errormsg || '',
    ms: g.items.reduce((a, t) => a + (Number(t.durations_ms) || 0), 0),
    items: g.items,
  }))
}

// 压缩标签行的一行文案（**精简**，用户 2026-10-25 要求「不要过多的显示」）：
// 两个数字 = 被压素材占压缩前上下文的百分比 → 摘要占压缩前上下文的百分比（字节口径）。
// 统计段缺失 ⇒ 只显示「压缩上下文」（**不编数**）。
export function compressLabel(r) {
  //   「压缩上下文  25.6% -> 3.4%」
  const c = parseCompress(r && r.usage)
  if (!c || !c.known) return '压缩上下文'
  const pct = (v) => v.toFixed(1) + '%'
  return `压缩上下文  ${pct(c.materialPct)} -> ${pct(c.summaryPct)}`
}

// 一条压缩标签行（roundlist.rtype=1）：内部机制压缩过一次 = 一行。
// 🔴 与它所属的普通轮**同轮号** ⇒ 树里不能把它当普通轮（会跟普通轮抢工具卡/事件），
//    单独摘出来挂在所属轮次**之前**渲染成一条分隔行。
function compressNode(r, no, mid) {
  const c = parseCompress(r.usage)
  return {
    key: `c${mid}_${no}`,
    type: 'compress',
    no,
    messageId: mid,
    label: compressLabel(r),
    system: r.systemmsg || '',
    user: r.usermsg || '',
    think: r.think || '',
    content: r.content || '',
    usage: r.usage || '',
    usageTokens: Number(r.usage_tokens) || 0,
    stats: c,
  }
}

export function detailNode(type, text, key) {
  const meta = DETAIL_TYPES[type]
  const s = typeof text === 'string' ? text : ''
  return {
    key, type, label: meta.label, col: meta.col, icon: meta.icon,
    text: s, len: s.length, emptyText: meta.emptyText || '',
  }
}

// 库回包 → 树节点（消息 → 轮次 → 明细）。
// 归位规则：轮次按 messageId 挂到消息下；工具/事件按 (messageId, roundId) 挂到轮次下；
//   messageId 为 0 的行（老数据）只按 roundId 归位。
export function normalizeTree(raw) {
  const src = raw || {}
  const messages = Array.isArray(src.messages) ? src.messages : []
  const rounds = Array.isArray(src.rounds) ? src.rounds : []
  const tools = Array.isArray(src.tools) ? src.tools : []
  const events = Array.isArray(src.events) ? src.events : []
  const limit = sessionLimitOf(rounds)
  const modelLimit = Number(src.context_window) || 0

  const byMsg = buildMessageNodes(messages)
  attachRoundNodes(byMsg, rounds, limit, modelLimit)
  attachToolNodes(byMsg, tools)
  attachEventNodes(byMsg, events)

  return { messages: [...byMsg.values()], limit, modelLimit }
}

// 消息节点：每条消息一个节点（轮次列表稍后由轮次回填）。
function buildMessageNodes(messages) {
  const byMsg = new Map()
  for (const m of messages) {
    const id = Number(m.id) || 0
    byMsg.set(id, {
      key: `m${id}`,
      id,
      live: false,
      model: m.model_id || '',
      question: m.message || '',
      summary: m.summary || '',
      resultSummary: m.result_summary || '',
      result: m.result || '',
      tasksteps: m.tasksteps || '',
      fileChanges: m.file_changes || '',
      runstatus: Number(m.runstatus) || 0,
      usageTokens: Number(m.usage_tokens) || 0,
      performtk: Number(m.performtk) || 0,
      subTokens: Number(m.sub_tokens) || 0,
      failedTokens: Number(m.failed_tokens) || 0,
      rounds: [],
      // 压缩标签行（rtype=1）：按 no 挂到所属轮次之前渲染
      compress: [],
    })
  }
  return byMsg
}

// 轮次 → 消息：轮次按 messageId 挂到消息下；压缩标签行单独挂到 compress 列表。
function attachRoundNodes(byMsg, rounds, limit, modelLimit) {
  // 轮次 → 消息
  for (const r of rounds) {
    const no = Number(r.round_id) || 0
    const mid = Number(r.message_id) || 0
    const msg = byMsg.get(mid)
    // 🔴 rtype=1 = 压缩标签行：与所属普通轮**同轮号** ⇒ 不进轮次列表（否则抢工具卡/事件），
    //    单独挂到消息的 compress 列表，渲染时画在所属轮次之前。
    if (Number(r.rtype) === 1) {
      if (msg) {
        if (!msg.compress) msg.compress = []
        msg.compress.push(compressNode(r, no, mid))
      }
      continue
    }
    const node = {
      key: `r${mid}_${no}`,
      no,
      messageId: mid,
      ctx: roundCtx(r, limit, modelLimit),
      performtk: Number(r.performtk) || 0,
      usageTokens: Number(r.usage_tokens) || 0,
      latencyMs: latencyOf(r),
      details: [
        // 错误排在最前：本轮异常（LLM 调用失败 / 模型复读压缩摘要等）必须第一眼看见。
        detailNode('error', r.error, `d${mid}_${no}_err`),
        detailNode('system', r.systemmsg, `d${mid}_${no}_sys`),
        detailNode('user', r.usermsg, `d${mid}_${no}_usr`),
        detailNode('compressed', r.compressed_ctx, `d${mid}_${no}_cctx`),
        detailNode('think', r.think, `d${mid}_${no}_think`),
        detailNode('content', r.content, `d${mid}_${no}_content`),
        detailNode('section', r.section, `d${mid}_${no}_section`),
      ],
      tools: [],
      events: [],
      live: [],
    }
    if (msg) msg.rounds.push(node)
  }
}

// 工具 → 轮次：按 (messageId, roundId) 归位到轮次节点。
function attachToolNodes(byMsg, tools) {
  // 工具 → 轮次
  const toolBuckets = new Map()
  for (const t of tools) {
    const key = `${Number(t.message_id) || 0}_${Number(t.round_id) || 0}`
    if (!toolBuckets.has(key)) toolBuckets.set(key, [])
    toolBuckets.get(key).push(t)
  }
  for (const [key, list] of toolBuckets) {
    for (const node of byMsg.values()) {
      const hit = node.rounds.find((rd) => rd.key === `r${key}`)
      if (hit) { hit.tools = groupTools(list); break }
    }
  }
}

// 运行事件 → 轮次：按 (messageId, roundId) 归位到轮次节点。
function attachEventNodes(byMsg, events) {
  // 运行事件 → 轮次
  const eventBuckets = new Map()
  for (const ev of events) {
    const key = `${Number(ev.message_id) || 0}_${Number(ev.round_id) || 0}`
    if (!eventBuckets.has(key)) eventBuckets.set(key, [])
    eventBuckets.get(key).push(ev)
  }
  for (const [key, list] of eventBuckets) {
    for (const node of byMsg.values()) {
      const hit = node.rounds.find((rd) => rd.key === `r${key}`)
      if (!hit) continue
      hit.events = list.map((ev, i) => ({
        key: `e${key}_${i}`,
        text: ev.content || '',
        level: ev.logtype || 'info',
        ts: Number(ev.ts_ms) || 0,
      }))
      break
    }
  }
}


// 轮耗时：来自 usage.latency_ms（没有 usage JSON 就没耗时 ⇒ 0，界面显示「—」）。
function latencyOf(r) {
  const u = parseUsage(r && r.usage)
  if (!u) return 0
  return Number(u.latency_ms) || 0
}

// 实时行归位：实时行只知道**轮号**，不知道属于哪条消息。
// 🔴 只与**最后一条消息**的轮次配对：实时行来自本次（最新）运行，
//   跟更早消息的同号轮次配对会把行挂到历史轮上（轮号是会话累计的，会重号）。
export function attachLive(tree, liveRows) {
  //   能对上轮号的挂到该轮（打「实时」标）；对不上的留在「实时（未落库）」组里。
  // 纯函数：返回新对象，**不改**传入的树（树存在运行模型里，是共享状态）。
  const t = tree || { messages: [], limit: 0 }
  const rows = Array.isArray(liveRows) ? liveRows : []
  if (!rows.length) return t
  const msgs = Array.isArray(t.messages) ? t.messages : []
  const last = msgs[msgs.length - 1]
  const { byRound, rest } = splitLiveRows(last, rows)

  const out = msgs.slice()
  if (last && byRound.size) {
    out[out.length - 1] = {
      ...last,
      rounds: last.rounds.map((rd) =>
        byRound.has(rd.key) ? { ...rd, live: (rd.live || []).concat(byRound.get(rd.key)) } : rd),
    }
  }
  if (rest.length) {
    out.unshift(liveMessageOf(rest))
  }
  return { messages: out, limit: t.limit }
}

// 实时行按轮号分组：对得上最后一消息轮号的进 byRound，对不上的进 rest。
function splitLiveRows(last, rows) {
  const rest = []
  const byRound = new Map()
  for (const row of rows) {
    const no = Number(row.round) || 0
    let hit = null
    if (last) hit = last.rounds.find((rd) => rd.no === no) || null
    if (hit) {
      if (!byRound.has(hit.key)) byRound.set(hit.key, [])
      byRound.get(hit.key).push(row)
    } else {
      rest.push(row)
    }
  }
  return { byRound, rest }
}

// 对不上轮号的实时行 → 单独一个「实时（未落库）」消息组（按轮号分组）。
function liveMessageOf(rest) {
  const groups = new Map()
  for (const row of rest) {
    const no = Number(row.round) || 0
    if (!groups.has(no)) groups.set(no, [])
    groups.get(no).push(row)
  }
  return {
    key: 'mlive',
    id: 0,
    live: true,
    model: '',
    question: '（本次运行，尚未落库）',
    summary: '', resultSummary: '', result: '', tasksteps: '', fileChanges: '',
    runstatus: 1, usageTokens: 0, performtk: 0,
    rounds: [...groups.entries()].sort((a, b) => a[0] - b[0]).map(([no, list]) => ({
      key: `rlive_${no}`,
      no,
      messageId: 0,
      ctx: { used: 0, limit: 0, ratio: 0, known: false, borrowed: false },
      performtk: 0,
      usageTokens: 0,
      latencyMs: 0,
      details: [],
      tools: [],
      events: [],
      live: list,
    })),
    compress: [],
  }
}

// 树的统计（左栏导航用）：总行数 / 告警数 / 每轮的行数与占用 / 子 Agent 数。
export function treeStats(tree) {
  const msgs = (tree && tree.messages) || []
  let rows = 0
  let alerts = 0
  const rounds = []
  for (const m of msgs) {
    for (const r of m.rounds) {
      const n = r.details.filter((d) => d.len > 0).length + r.tools.length + r.events.length + r.live.length
      rows += n
      const fails = r.tools.filter((g) => !g.ok).length
      const errs = r.events.filter((e) => e.level === 'error').length
      alerts += fails + errs
      rounds.push({
        key: r.key, messageKey: m.key, no: r.no, rows: n, ctx: r.ctx,
        fail: fails + errs, live: !!m.live, question: m.question,
        subs: (r.subs || []).length,
      })
    }
  }
  const subs = (tree && tree.subAgents) || []
  let subAlerts = 0
  for (const s of subs) {
    if (s.alert) subAlerts += 1
  }
  return { rows, alerts, rounds, subTotal: subs.length, subAlerts }
}

// 「只看告警」过滤：只留**有告警的轮次**，且轮内只留失败的工具组与 error 级运行事件。
// 「只看子 Agent」过滤：只留挂了子 Agent 的轮次，轮内只留子 Agent 区块（主会话明细留骨架）。
// 与平铺视图同语义（只看告警行），不把普通明细行混进来。
export function filterTree(tree, mode) {
  if (mode !== 'alert' && mode !== 'sub') return tree
  const msgs = (tree && tree.messages) || []
  const out = []
  for (const m of msgs) {
    const rounds = []
    for (const r of m.rounds) {
      const subs = r.subs || []
      if (mode === 'sub') {
        if (!subs.length) continue
        rounds.push({ ...r, details: [], tools: [], events: [], live: [], subs })
        continue
      }
      const tools = r.tools.filter((g) => !g.ok)
      const events = r.events.filter((e) => e.level === 'error')
      const keepSubs = subs.filter((s) => s.alert)
      if (!tools.length && !events.length && !keepSubs.length) continue
      rounds.push({ ...r, details: [], tools, events, live: [], subs: keepSubs })
    }
    if (rounds.length) out.push({ ...m, rounds })
  }
  return { ...tree, messages: out }
}

// 占用占比的展示文案（与对话区轮次徽标同口径：fmtPct / fmtTokens）。
export function ctxText(ctx) {
  if (!ctx || !ctx.known) return { pct: '—', used: fmtTokens(ctx ? ctx.used : 0), limit: '' }
  return {
    pct: fmtPct(ctx.ratio, true),
    used: fmtTokens(ctx.used),
    limit: fmtTokens(ctx.limit),
  }
}
