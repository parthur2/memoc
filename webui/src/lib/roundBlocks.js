// roundBlocks.js —— 对话区「每个 round 一个段落」的消息分段纯函数。
// 为什么需要它：一条助手消息 = 一次提问的**全部执行轮**（实时气泡把各轮正文累加进同一个气泡）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { pushChunk } from './chunkText'

export function ensureBlock(blocks, round) {
  const list = Array.isArray(blocks) ? blocks : []
  const r = Number(round) || 0
  if (r > 0) {
    const hit = list.find((b) => b.round === r)
    if (hit) return { list, hit }
    const blk = { round: r, text: '', reasoning: '', live: false }
    return { list: [...list, blk], hit: blk }
  }
  if (list.length) return { list, hit: list[list.length - 1] }
  const blk = { round: 0, text: '', reasoning: '', live: false }
  return { list: [blk], hit: blk }
}

// 往指定轮块追加文本（field = 'text' | 'reasoning'）；轮块不存在则建。
// 🔴 正文/思考改**分块追加**（lib/chunkText.js）：追加 O(1)、零大字符串分配；
//    文本要真读时才 join（见 lib/chunkText.textOf）。
export function appendBlock(blocks, round, field, delta) {
  const d = typeof delta === 'string' ? delta : ''
  if (!d) return Array.isArray(blocks) ? blocks : []
  const { list, hit } = ensureBlock(blocks, round)
  // 思考增量 ⇒ 该轮进入「正在思考」；正文增量 ⇒ 该轮思考结束（固定显示）。
  const live = field === 'reasoning'
  return list.map((b) => {
    if (b === hit) return { ...b, [field]: pushChunk(b[field], d), live }
    return b.live ? { ...b, live: false } : b
  })
}

// 建一个空轮块（该轮只有工具调用、没有正文/思考时用 —— 让工具卡有位置）。
// 已存在的块：工具事件说明该轮的模型调用**已经结束** ⇒ 若它还在 live 就结束掉
// （只有思考、没有正文的轮：正文增量不会来，live 不会被别的路径清掉 ⇒ 动态图标会一直转）。
export function touchBlock(blocks, round) {
  const r = Number(round) || 0
  if (r <= 0) return Array.isArray(blocks) ? blocks : []
  const list = Array.isArray(blocks) ? blocks : []
  const hit = list.find((b) => b.round === r)
  if (hit) {
    return hit.live ? list.map((b) => (b === hit ? { ...b, live: false } : b)) : list
  }
  return [...list, { round: r, text: '', reasoning: '', live: false }]
}

// 写该轮的 token 用量明细（JSON 原文）。
// usage 为空串 ⇒ 不动（老轮 / 没落库的轮没有用量明细，不写空串占位）。
export function setBlockUsage(blocks, round, usage) {
  const u = typeof usage === 'string' ? usage : ''
  if (!u) return Array.isArray(blocks) ? blocks : []
  const { list, hit } = ensureBlock(blocks, round)
  return list.map((b) => (b === hit ? { ...b, usage: u } : b))
}

// 工具行按轮分组：round → 行数组。轮号无效（0）的行归到 0 号组（兜底）。
export function groupCardsByRound(feed) {
  const map = new Map()
  const list = Array.isArray(feed) ? feed : []
  for (const row of list) {
    const k = Number(row && row.round) || 0
    if (!map.has(k)) map.set(k, [])
    map.get(k).push(row)
  }
  return map
}

// 全部消息块覆盖到的轮号集合（用来判断哪些工具行「无处可挂」）。
export function coveredRounds(messages) {
  const set = new Set()
  const list = Array.isArray(messages) ? messages : []
  for (const m of list) {
    const blocks = (m && m.rounds) || []
    for (const b of blocks) set.add(Number(b.round) || 0)
  }
  return set
}

// 把「没有轮块可挂」的工具行分成两类 —— 对话区渲染的口径真源。
// 🔴 2026-10-25 用户要求：**不再渲染「更早轮次」孤儿块**（那坨卡曾被误当成「跟库对不上」）。
// 🔴 missing 必须就地补块（不能当成「更早」）：那不是「更早」，是**当前这条消息的执行轮**：
export function partitionOrphanCards(feed, covered, hasMore = false) {
  const list = Array.isArray(feed) ? feed : []
  const set = covered instanceof Set ? covered : new Set(covered || [])
  let minCovered = 0
  for (const r of set) {
    const v = Number(r) || 0
    if (v > 0 && (minCovered === 0 || v < minCovered)) minCovered = v
  }
  const older = []
  const missing = []
  const noBlocks = minCovered === 0
  for (const row of list) {
    const r = Number(row && row.round) || 0
    if (set.has(r)) continue
    if (noBlocks) {
      missing.push(row)
      continue
    }
    // 轮号 0 = 协议没带轮号（老数据/异常）⇒ 无处可挂 ⇒ 不进对话区（右侧工具面板里仍可见）。
    if (r <= 0) {
      older.push(row)
      continue
    }
    if (r >= minCovered || !hasMore) missing.push(row)
    else older.push(row)
  }
  return { older, missing, minCovered }
}

// 「轮块缺失」的工具行该挂到哪条消息下标（按轮号在消息序列里的时间位置）。
// 规则：找**轮号小于 R 的最后一条消息**（R 紧随其后）；没有 ⇒ 找**轮号大于 R 的第一条消息**
// （R 在其之前）；都没有 ⇒ -1（调用方渲染成独立块）。
export function ownerIndexOfRound(messages, round) {
  const list = Array.isArray(messages) ? messages : []
  const r = Number(round) || 0
  let before = -1
  let after = -1
  for (let i = 0; i < list.length; i += 1) {
    const blocks = (list[i] && list[i].rounds) || []
    if (!blocks.length) continue
    let lo = Infinity
    let hi = -Infinity
    for (const b of blocks) {
      const v = Number(b && b.round) || 0
      if (v < lo) lo = v
      if (v > hi) hi = v
    }
    if (hi < r) before = i
    if (after < 0 && lo > r) after = i
  }
  return before >= 0 ? before : after
}
