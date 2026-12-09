// sessionRestore.js —— 「切回会话」的对账与补齐（纯函数；node 侧可单测，不依赖 React / 桥）。
// 三条决策：消息合并（mergeSessionMessages）/ 运行态恢复（runStateFromTree）/ 汇总（planSessionRestore）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { textOf, textLen } from './chunkText'

function overlay(local, db, preferDb) {
  const localText = textOf(local && local.content)
  const dbText = textOf(db && db.content)
  const keepLocal = !preferDb && localText.length > dbText.length
  const next = {
    ...local,
    dbId: Number(db.dbId) || Number(local.dbId) || 0,
    content: keepLocal ? localText : dbText,
    reasoning: keepLocal ? textOf(local.reasoning) : textOf(db.reasoning),
    rounds: keepLocal ? (local.rounds || []) : (db.rounds || []),
    time: local.time || db.time || '',
  }
  // 库里没有带来新东西 ⇒ 原样返回（否则 mergeMessages 会白白 dispatch 一次重渲染）。
  const same = Number(db.dbId) === (Number(local.dbId) || 0)
    && dbText === localText
    && textOf(db.reasoning) === textOf(local.reasoning)
    && (db.rounds || []).length === (local.rounds || []).length
  return same ? local : next
}

// 「库里这条就是本地这条」的判定：库里正文为空 ⇒ 不可认领；本地为空（占位还没出字）⇒ 可认领；
//   两边互为前缀（本地是流式半截、库里是最终稿）⇒ 可认领。
function claimable(localText, dbText) {
  const lt = String(localText || '')
  const dt = String(dbText || '')
  if (!dt) return false
  if (!lt) return true
  return dt.startsWith(lt) || lt.startsWith(dt)
}

// 库内一行的唯一键：**行号 + 角色**。
// 🔴 后端 load_session_history 把一行 messagelist **展开成 user / assistant 两条**（同源同 id，
//    见 session_store.cpp::loadPage 的 m.id = r.message_row_id）⇒ 只按 id 建表会把 user 行
function msgKey(m) {
  //    覆盖成 assistant 行 ⇒ 用户那条消息被换成助手正文。必须带角色。
  return `${Number(m && m.dbId) || 0}:${(m && m.role) || ''}`
}

// 在库里给本地这条未落库消息找对应行：同 role、未被占用，从最新往回找第一条可认领的。
function pickClaim(localMsg, db, used) {
  const cands = db.filter((m) => !used.has(msgKey(m)) && m.role === localMsg.role)
  for (let i = cands.length - 1; i >= 0; i -= 1) {
    if (claimable(textOf(localMsg.content), textOf(cands[i].content))) return cands[i]
  }
  return null
}

// 合并库里最新一页与本地消息：库里的历史行按「行号 + 角色」覆盖本地同名行；本地未落库的消息
//   能认领到库里行就认领（正文取库里最终稿 ⇒ 补上「完成事件丢失」丢掉的正文）；库里多出来的行
//   与剩余本地消息按 role 顺序配对（只替换助手消息 ⇒ 用户消息永不被吞），配不上的追加到末尾。
export function mergeSessionMessages(localMsgs = [], dbMsgs = []) {
  const local = Array.isArray(localMsgs) ? localMsgs : []
  const db = (Array.isArray(dbMsgs) ? dbMsgs : [])
    .filter((m) => m && Number(m.dbId) > 0)
    .sort((a, b) => Number(a.dbId) - Number(b.dbId))
  if (!db.length) return local
  const byId = new Map(db.map((m) => [msgKey(m), m]))
  const used = new Set()
  const out = []
  const pending = []
  for (const lm of local) {
    const lid = Number(lm.dbId) || 0
    if (lid > 0) {
      const dm = byId.get(msgKey(lm))
      if (dm) { used.add(msgKey(dm)); out.push(overlay(lm, dm)) } else out.push(lm)
      continue
    }
    const claim = pickClaim(lm, db, used)
    if (claim) { used.add(msgKey(claim)); out.push(overlay(lm, claim)) }
    else { out.push(lm); pending.push(lm) }
  }
  for (const dm of db.filter((m) => !used.has(msgKey(m)))) {
    const idx = pending.findIndex((lm) => lm.role === dm.role && lm.role === 'assistant')
    if (idx < 0) { out.push(dm); continue }
    const lm = pending.splice(idx, 1)[0]
    const at = out.indexOf(lm)
    // 兜底配对：库里那条**就是**这一轮落库后的最终稿 ⇒ 一律以库里为准
    // （典型场景：断链时界面留的是「错误通道无响应」提示气泡，它比真实答案短 ⇒ 不能按长度保留本地）。
    const merged = overlay(lm, dm, true)
    if (at >= 0) out[at] = merged
    else out.push(merged)
  }
  return out
}

// 从层级树取「最后轮号 + 该轮开始时刻」，配合后端状态给出运行态恢复值。
// 轮开始时刻 = roundlist 行的 createtime（轮次行由 RoundPersister 在本轮第一片正文落库前建行 ⇒ 约等于轮开始）。
// 后端不在跑 ⇒ 不给起点（否则计时器会一直涨）。
export function runStateFromTree(tree, status) {
  const rounds = (tree && Array.isArray(tree.rounds)) ? tree.rounds : []
  let no = 0
  let ts = 0
  for (const r of rounds) {
    const n = Number(r && r.round_id) || 0
    if (n > no) { no = n; ts = Number(r && r.ts_ms) || 0 }
  }
  const st = String(status || '')
  const active = st === 'running' || st === 'cancelling'
  return { round: no, startedAtMs: active ? ts : 0, active }
}

// 切回对账的汇总决策：status = 后端 chat_status 的三态；gained = 库里正文比本地更全
//   （⇒ 那一轮确实已落库结束，本地假的「运行中」可以收掉）。
export function planSessionRestore({ status, typing, localMessages, dbMessages, tree } = {}) {
  const st = String(status || 'idle')
  const running = st === 'running' || st === 'cancelling'
  const local = Array.isArray(localMessages) ? localMessages : []
  const merged = mergeSessionMessages(local, dbMessages)
  const gained = merged.some((m, i) => {
    const prev = local[i]
    return prev && textLen(m.content) > textLen(prev.content)
  })
  const changed = merged.length !== local.length || merged.some((m, i) => m !== local[i])
  const run = runStateFromTree(tree, st)
  return {
    typing: running ? true : (gained ? false : typing),
    messages: changed ? merged : null,
    run: run.round > 0 ? run : null,
    finished: gained,
  }
}
