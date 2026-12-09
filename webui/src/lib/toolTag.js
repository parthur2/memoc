// toolTag.js —— 工具卡的**跨源去重**（一次工具调用只出一张卡）。
// 🔴 真源 = 后端给的去重标签（toolcalls.tag，与实时 tool 事件里同一个值）⇒ 实时行与历史行按标签配对。
//    老数据没有标签 ⇒ 不参与跨源去重（历史事实，不编标签）。
export function tagOf(row) {
  return String((row && row.tag) || '')
}

// 按标签配对去重：实时行优先（带 running→完成 的状态迁移），历史那份丢掉；返回 { kept, live }。
// 🔴 丢掉历史行时要把它的 toolcall_id 搬到实时行（父子关联键 ⇒ 子 Agent 仍挂在那张卡上；
//    不搬的话调度工具卡只剩空壳 —— 入参/出参对调度工具本就隐藏 ⇒ 看着像「工具不见了」）。
export function dedupeHydratedByTag(hist, live) {
  const list = Array.isArray(hist) ? hist : []
  const liveList = Array.isArray(live) ? live : []
  const liveByTag = new Map()
  for (const r of liveList) {
    const t = tagOf(r)
    if (t) liveByTag.set(t, r)
  }
  if (!liveByTag.size) return { kept: list, live: liveList }
  const kept = []
  const idByTag = new Map()
  for (const r of list) {
    const t = tagOf(r)
    const hit = t ? liveByTag.get(t) : null
    if (hit) {
      const id = Number(r.toolcall_id) || 0
      if (id && !Number(hit.toolcall_id)) idByTag.set(t, id)
      continue
    }
    kept.push(r)
  }
  if (!idByTag.size) return { kept, live: liveList }
  const enriched = liveList.map((r) => {
    const t = tagOf(r)
    const id = t ? idByTag.get(t) : 0
    if (!id || Number(r.toolcall_id)) return r
    return { ...r, toolcall_id: id }
  })
  return { kept, live: enriched }
}
