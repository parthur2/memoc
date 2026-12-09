// queueSend.js —— 发送决策的纯函数（会话忙/闲 × 队列空/非空 ⇒ 直接发送 or 排队）。
// 🔴 口径（用户原话）：已有消息队列 ⇒ 排队；消息队列为空 ⇒ 直接发送。直接发送**不入队**
//    ⇒ messagequeuelist 只在真正排队时才有行（不再「写入即被删」）。忙 ⇒ 排队；查不到 ⇒ 排队。
export const SEND_MODE_DIRECT = 'direct'
export const SEND_MODE_QUEUE = 'queue'

// 队列行分两类：待发普通项（msgflag=0，未执行的用户消息）与插入项（msgflag=1，信息补充）。
export function splitQueueRows(rows) {
  const list = Array.isArray(rows) ? rows : []
  const pending = []
  const inserts = []
  list.forEach((r) => {
    if (Number(r && r.msgflag) === 1) inserts.push(r)
    else pending.push(r)
  })
  return { pending, inserts }
}

// 发送方式决策：直接发送（不入队）还是入队排队。
// 🔴 lastFailed = 上次收口失败（LLM 调用失败等）⇒ 当前任务**没做完** ⇒
//    队列里的消息不许抢占 ⇒ 用户新发的这条**直接发送**（不入队）。
export function decideSendMode({ busy, peekOk, pendingCount, lastFailed }) {
  if (busy) return SEND_MODE_QUEUE
  if (lastFailed) return SEND_MODE_DIRECT
  if (!peekOk) return SEND_MODE_QUEUE
  if (Number(pendingCount) > 0) return SEND_MODE_QUEUE
  return SEND_MODE_DIRECT
}

// 直接发送时把「插入项」一起消费：行 id 随 chat_start 下发（后端跑起来后删这些行），
// 文本随 insert_msg 下发（并入本轮上下文 + 落 roundlist.insert_msg）。
// 🔴 插入项搭不到队首普通项的便车（队首没普通项时 queue_take 不回 inserts）⇒ 会永远没人消费。
export function buildDirectSendOptions(inserts) {
  const list = Array.isArray(inserts) ? inserts : []
  const queueIds = list.map((r) => Number(r && r.id)).filter((n) => n > 0)
  const insertMsg = list.map((r) => String((r && r.message) || '')).filter(Boolean).join('\n')
  return { queueIds, insertMsg }
}

// 「插入」按钮的乐观更新：把这一条就地标成插入模式（不等后端那次写库）。
// 🔴 为什么：后端那次写库要等 SQLite 写锁（现场点了 17.7 秒才生效）⇒ 等它回来才改界面
//    ⇒ 用户以为没点上 ⇒ 反复点。失败时调用方从库里重拉真值回滚。
export function applyOptimisticInsert(rows, id) {
  const list = Array.isArray(rows) ? rows : []
  const target = Number(id) || 0
  if (!target) return list
  return list.map((r) => (r && Number(r.id) === target ? { ...r, msgflag: 1 } : r))
}

// 「停止&插入」的反馈口径：后端回包决定说什么（**不许静默**）。
// res = queue_pump 的回包 {ok, started, running, error}；live = 前端看到的会话是否在跑。
// kind: started（已起新一轮）/ interrupting（已请求中断，等收口）/ failed（没启动，要说清原因）。
export function stopInsertFeedback(res, live) {
  const started = !!(res && res.started)
  if (started) return { kind: 'started', text: '已用这条发起新一轮' }
  const running = !!(res && res.running) || !!live
  if (running) return { kind: 'interrupting', text: '已请求中断当前轮，这条将作为下一轮发出' }
  const why = res && res.ok === false
    ? `（${res.error || '桥命令失败'}）`
    : '（后端没选中它 —— 可能已被标成「插入」或已失效）'
  return { kind: 'failed', text: `这条没能启动${why}；它仍在待发队列里` }
}
