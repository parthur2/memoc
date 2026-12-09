// runmodel_hydrate.js —— 「历史会话回灌」这一块（从 runmodel.js 拆出，runmodel.js 顶破 30KB 红线）。
// 只管「把库里的历史数据灌回模型」；实时事件的折叠（applyRound / applyTool / …）仍在 runmodel.js。
// 🔴 合并语义 = 前置历史、保留实时；跨源同一次调用按去重标签配对、丢历史那份（并搬 toolcall_id）。
import { attachSubAgents, subAgentNodes } from './subAgentLog'
import { mergeSubAgentRounds, mergeSubAgentStatus, subAgentsFromHistory } from './subAgents'
import { normalizeTree } from './logTree'
import { dedupeHydratedByTag } from './toolTag'
import { DB_LOG_MAX } from './logRows'

// 各条目的条数上限（与 runmodel.js 的 CAP 同口径；这里只用到 feed/alerts/dbLogs）。
export const CAP = { feed: 300, alerts: 200, logs: 800, dbLogs: DB_LOG_MAX }

const HYDRATE_PREFIX = 'h'
function isHydratedKey(key) {
  return typeof key === 'string' && key.charAt(0) === HYDRATE_PREFIX
}
function capTail(arr, cap) {
  return arr.length > cap ? arr.slice(arr.length - cap) : arr
}
function mergeHydrated(list, incoming, cap) {
  const hist = (Array.isArray(incoming) ? incoming : []).filter((r) => r && r.key)
  const live = (Array.isArray(list) ? list : []).filter((r) => r && !isHydratedKey(r.key))
  const { kept, live: liveRows } = dedupeHydratedByTag(hist, live)
  return capTail(kept.concat(liveRows), cap)
}
// 历史工具行的 toolcall_id ⇒ 行键（父子关联：调度工具卡 ↔ 它派生的子 Agent）。
function toolcallKeyOf(feed) {
  const m = new Map()
  for (const r of feed || []) {
    const id = Number(r && r.toolcall_id) || 0
    if (id && !m.has(id)) m.set(id, String(r.key || ''))
  }
  return (id) => m.get(id) || ''
}
// 历史子 Agent 与实时子 Agent 合并：同名以实时为准（实时更全），但实时没有落点时保留历史的。
function mergeSubAgents(live, hist) {
  const out = { ...(hist || {}) }
  for (const id of Object.keys(live || {})) {
    const l = live[id]
    const h = hist ? hist[id] : null
    if (!h) { out[id] = l; continue }
    const rounds = mergeSubAgentRounds(h.rounds, l.rounds)
    // 🔴 实时条目没有 messageId（那是后端按历史回包给的）⇒ 取历史那份，否则会丢掉「属于当前这一轮」的判据。
    out[id] = l.toolKey
      ? { ...h, ...l, rounds }
      : { ...l, rounds, toolKey: h.toolKey, messageId: h.messageId }
  }
  return out
}
// 库回包 → 日志页的层级树（含子 Agent 区块：子 Agent 挂在派生它的那一轮之下）。
// 参数：treeRaw = load_session_tree 回包；subs = load_session_subagents 回包的 agents。
// 返回：归一后的树（页面只渲染，不解析）。
function buildDbTree(treeRaw, subs) {
  const t = normalizeTree(treeRaw)
  return attachSubAgents(t, subAgentNodes(subs, t.limit, t.modelLimit))
}
// 运行态恢复（切回会话的对账结果）：轮号 / 计时起点 / 是否在跑。
// 后端不在跑 ⇒ startedAtMs 不给（否则计时器会一直涨）。
export function applyRestoreRun(s, run) {
  if (!run) return s
  return {
    ...s,
    round: Number(run.round) || s.round,
    startedAtMs: Number(run.startedAtMs) || s.startedAtMs,
    active: !!run.active,
  }
}
// feed 行 ⇒ trace 行（形状与 runmodel.js 的 applyTool 一致：key/name/ok/ms/round/out）。
// 🔴 回灌时必须重建 trace：Z4 TraceBar 的数据真源就是 trace[]，不重建 ⇒ F5 后 trace 空着，
//   而 round 已是落库轮号 ⇒ 界面写「r86 本轮还没有工具调用」，与对话区里同一轮的工具卡打架。
function traceFromFeed(feed) {
  const out = []
  for (const r of feed || []) {
    if (!r || !r.key) continue
    out.push({
      key: r.key,
      name: r.name,
      ok: r.ok !== false,
      ms: r.ms,
      round: Number(r.round) || 0,
      // 失败原因：历史路径的真源是 toolcalls.errormsg（err），没有才退回 output。
      out: r.ok !== false ? '' : String(r.err || r.out || '').slice(0, 200),
    })
  }
  return capTail(out, CAP.feed)
}
// 工具行回灌（hydrateFeed）：库里的历史行补回模型。
export function applyHydrateFeed(s, rows) {
  const ts = rows && typeof rows.tasksteps === 'string' ? rows.tasksteps : ''
  const feed = mergeHydrated(s.feed, rows && rows.feed, CAP.feed)
  const histSubs = subAgentsFromHistory(rows && rows.subs, toolcallKeyOf(feed))
  const next = {
    ...s,
    feed,
    // Z4 TraceBar 的步骤序列：跟 feed 同源重建（feed 已有库内历史行 ⇒ 刷新后不再空着）。
    // 🔴 feed 为空 ⇒ 不动 trace（这次回灌没有工具行 ⇒ 没有新事实可据，原样留着）。
    trace: feed.length ? traceFromFeed(feed) : s.trace,
    // 日志页的库内历史行：每次回灌**整批替换**（快照语义），实时行不动。
    dbLogs: mergeHydrated(s.dbLogs, rows && rows.logs, CAP.dbLogs),
    // 日志页的层级树：同样是**快照**（每次回灌整批替换）⇒ 归一化在这里做一次，
    //   页面只消费归一后的树，不再自己解析回包。
    dbTree: rows && rows.tree ? buildDbTree(rows.tree, rows.subs) : s.dbTree,
    // 告警行同样回灌：「警告/错误」页签要显示**历史**失败（oplogs / toolcalls），
    // 不只是本次进程内收到的事件 ⇒ 切走再切回来，告警不能清空。
    alerts: mergeHydrated(s.alerts, rows && rows.alerts, CAP.alerts),
    // 子 Agent 的历史对话（切换会话后不丢）：按父调度工具卡归组，与实时流同一形状。
    subAgents: mergeSubAgents(s.subAgents, histSubs),
    // tasksteps：有值才覆盖（两个 hydrate 来源 —— 工具行 / 历史 tasksteps —— 各自到达，
    // 缺哪个就保留现状，不被另一次 hydrate 的空值擦掉）。
    tasksteps: ts || s.tasksteps,
    _hydrate: null,
  }
  return rows && rows.run ? applyRestoreRun(next, rows.run) : next
}
// 两次 hydrate 抢在 reset 前到达时的合并（同一 sid）：feed/logs/alerts 拼接、tasksteps 取非空。
// 否则 _hydrate 单槽会被后到的覆盖，先到的那份数据永久丢失。
export function mergeHydrateRows(prev, next) {
  const p = prev || {}
  const n = next || {}
  return {
    feed: (p.feed || []).concat(n.feed || []),
    logs: (p.logs || []).concat(n.logs || []),
    // 树是**快照**不是追加 ⇒ 取后到的那份（没有就沿用先到的）。
    tree: n.tree || p.tree,
    alerts: (p.alerts || []).concat(n.alerts || []),
    // 子 Agent 的调度卡（父工具调用 → 子 Agent）：两次回灌各带一批 ⇒ 拼接。
    subs: (p.subs || []).concat(n.subs || []),
    // 运行态恢复是**单值**（不是拼接）⇒ 取后到的那份。
    run: n.run || p.run,
    tasksteps: (typeof n.tasksteps === 'string' && n.tasksteps) ? n.tasksteps : (p.tasksteps || ''),
  }
}
// sid 不等于当前模型的会话 ⇒ 还没 reset 到（回包抢在 useRunModel 的 reset effect 前面）
// 或用户已切走。挂到 _hydrate：前者在 reset(sid) 时灌入，后者在下一次 reset 时被丢弃。
export function applyHydrateAction(s, action) {
  const rows = action.rows || {}
  if (action.sid && action.sid !== s.sid) {
    const prev = (s._hydrate && s._hydrate.sid === action.sid) ? s._hydrate.rows : null
    return { ...s, _hydrate: { sid: action.sid, rows: mergeHydrateRows(prev, rows) } }
  }
  return applyHydrateFeed(s, rows)
}
// 日志页专用的回灌（hydrateLogPage）。
// 🔴 为什么不能复用 hydrateFeed：feed 的历史行与实时行各有各的语义（feed 按去重标签配对、
//   只留一份；日志页要的是库里那一份快照）⇒ 刷新走独立通道，不碰 feed / 告警 / 步骤。
export function applyHydrateLogPage(s, rows) {
  return {
    ...s,
    dbLogs: mergeHydrated(s.dbLogs, rows && rows.logs, CAP.dbLogs),
    dbTree: rows && rows.tree ? buildDbTree(rows.tree, rows.subs) : s.dbTree,
    // 🔴 库里的子 Agent 终态回灌到实时条目（只改 status）：中断时 done 事件可能没送到前端
    //    ⇒ 实时条目停在「running」⇒ 界面显示「还在激活」，而库里已是「已中断」。
    subAgents: mergeSubAgentStatus(s.subAgents, rows && rows.subs),
  }
}
