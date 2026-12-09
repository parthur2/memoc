// subAgentLog.js —— Z2「日志」页的子 Agent 模型（子 Agent 的轮次挂在**派生它的那一轮**之下）。
// 为什么单独一层：子 Agent 的轮号空间独立（自己的 sr1/sr2…），混进主会话轮次会撞号；
//   而 roundlist.msg_id=0 ⇒ 子 Agent 的轮次挂不到任何消息下 ⇒ 只能挂在父调度调用所在的那一轮。
import { roundCtx, detailNode, groupTools } from './logTree'

// 子 Agent 的头部明细行（任务书 / 错误 / 结果摘要 / 文件变更）—— 列名即库列名。
function subAgentHeadDetails(a) {
  const out = []
  const push = (type, text) => {
    const s = String(text || '')
    if (s.trim()) out.push(detailNode(type, s, `sa${a.subid}_${type}`))
  }
  push('message', a.message)
  push('error', a.errormsg)
  push('result', a.result_summary)
  push('file', a.file_changes)
  return out
}

// 一个子 Agent 的轮次 → 日志页的轮次节点（与主会话轮次同形状：ctx / 明细 / 工具）。
// 参数：r = 后端回包里的轮次；sa = 所属子 Agent；limit = 会话内借来的上限；modelLimit = 模型库上限。
// 返回：轮次节点。
function subRoundNode(r, sa, limit, modelLimit) {
  const no = Number(r.round_no) || 0
  const tools = groupTools(r.tools || [])
  return {
    key: `sar${sa.subid}_${no}`,
    no,
    messageId: 0,
    ctx: roundCtx(r, limit, modelLimit),
    performtk: Number(r.performtk) || 0,
    usageTokens: Number(r.usage_tokens) || 0,
    latencyMs: latencyOf(r),
    details: [
      detailNode('error', r.error, `sar${sa.subid}_${no}_err`),
      detailNode('think', r.think, `sar${sa.subid}_${no}_think`),
      detailNode('content', r.content, `sar${sa.subid}_${no}_content`),
    ],
    tools,
    events: [],
    live: [],
  }
}

// 轮耗时：来自 usage.latency_ms（没有 usage JSON 就是没有耗时 ⇒ 0，界面显示「—」）。
function latencyOf(r) {
  try {
    const u = JSON.parse(String(r.usage || ''))
    return Number(u && u.latency_ms) || 0
  } catch (e) {
    return 0
  }
}

// 后端回的子 Agent 列表 → 日志页的子 Agent 节点（头 + 逐轮明细 + 父调用落点）。
// 参数：agents = 后端回包里的 agents；limit = 会话内借来的上限；modelLimit = 模型库上限。
// 返回：子 Agent 节点数组（按 subid 升序）。
export function subAgentNodes(agents, limit, modelLimit) {
  const out = []
  for (const a of agents || []) {
    const subid = Number(a.subid) || 0
    if (!subid) continue
    out.push({
      key: `sa${subid}`,
      subid,
      title: String(a.title || ''),
      status: String(a.status_text || ''),
      alert: a.alert === true,
      durationMs: Number(a.duration_ms) || 0,
      usageTokens: Number(a.usage_tokens) || 0,
      cost: a.cost || null,
      parentToolcallId: Number(a.parent_toolcall_id) || 0,
      parentToolName: String(a.parent_tool_name || ''),
      parentMessageId: Number(a.parent_message_id) || 0,
      parentRound: Number(a.parent_round) || 0,
      details: subAgentHeadDetails(a),
      rounds: (a.rounds || []).map((r) => subRoundNode(r, a, limit, modelLimit)),
    })
  }
  out.sort((x, y) => x.subid - y.subid)
  return out
}

// 把子 Agent 挂到树上：按 (父调用的消息号, 父调用的轮号) 归位到那一轮之下。
// 参数：tree = 日志页的树；nodes = subAgentNodes 的结果。返回：挂了子 Agent 的树（不改原对象）。
export function attachSubAgents(tree, nodes) {
  if (!tree) return tree
  const list = nodes || []
  if (!list.length) return { ...tree, subAgents: [], orphans: [] }
  const messages = (tree.messages || []).map((m) => ({
    ...m,
    rounds: m.rounds.map((r) => ({ ...r, subs: [] })),
  }))
  const orphans = []
  for (const n of list) {
    let hit = null
    for (const m of messages) {
      if (m.id !== n.parentMessageId) continue
      hit = m.rounds.find((r) => r.no === n.parentRound) || null
      if (hit) break
    }
    // 挂不上父调用的（库里被并发上限拒绝的那种）⇒ 单独一组，如实呈现，不塞进别的轮次。
    if (hit) hit.subs.push(n)
    else orphans.push(n)
  }
  return { ...tree, messages, subAgents: list, orphans }
}
