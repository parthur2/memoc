// webui/src/app/useAppQueue.js —— 会话级用户消息队列（待发项）的状态 + 桥命令编排。
// 队列只装「还没发出去」的用户消息；已发生的、正在发生的不在队列里（不可删）。
// 🔴 队列的**消费调度在后端**（queue_pump）：前端只负责入队、显示面板、请后端看一眼队列。
import { useState } from 'react'
import {
  QUEUE_FLAG_INSERT, queueAdd, queueDelete, queueList, queuePump, queueSetFlag, queueUpdate,
} from '../lib/bridge'
import { showToast } from '../lib/toast'
import { applyOptimisticInsert } from '../lib/queueSend'
import { DRAFT_SID } from './appConsts'

// 队列定位：conversation_id = 会话的 TEXT sid（与 load_session_history 完全同口径）；
// project_id = 会话行上的项目，没登记时回落当前 focus，再回落 0（未指定项目 inbox）。
// 草稿会话（DRAFT_SID）没有库行 ⇒ 返回 null（无处可排队）。
export function resolveQueueTarget(sid, { stateRef, focusRef }) {
  if (!sid || sid === DRAFT_SID) return null
  const s = stateRef.current.sessions[sid]
  const projectId = s?.project_id ?? focusRef.current.projectId ?? 0
  return { projectId: Number(projectId) || 0, conversationId: sid }
}

function useQueueStore(props) {
  const { focusRef, stateRef } = props

  // 队列面板的数据源（**只装待发项**）+ 正在编辑的那一项。
  const [queueRows, setQueueRows] = useState([])
  // { id, text, sid }
  const [pendingEdit, setPendingEdit] = useState(null)

  // 拉一次队列：只更新「当前会话」的列表（切走了就别覆盖当前面板）。
  // silent=true 用于后台刷新（打开会话 / 每轮结束）—— 失败只留日志，不弹提示打扰用户。
  async function refreshQueue(sid, opts = {}) {
    const target = resolveQueueTarget(sid, { stateRef, focusRef })
    if (!target) {
      if (stateRef.current.activeSessionId === sid) setQueueRows([])
      return []
    }
    let rows = []
    try {
      rows = (await queueList(target)).rows
    } catch (e) {
      rows = []
      if (opts.silent) {
        // eslint-disable-next-line no-console
        console.warn('[queue] queue_list 失败:', e?.message)
      } else {
        showToast(`读取消息队列失败：${e?.message || e}`)
      }
    }
    if (stateRef.current.activeSessionId === sid) setQueueRows(rows)
    return rows
  }

  return { pendingEdit, queueRows, refreshQueue, setQueueRows, setPendingEdit }
}

// 窥探队列现状（**不写 state**）：发送决策要知道「队列里还有没有待发的普通项」。
// ok=false ⇒ 查不到 ⇒ 调用方按「队列非空」处理（保守排队，不撞后端 busy 预检）。
function useQueuePeek(props) {
  const { focusRef, stateRef } = props

  async function peekQueue(sid) {
    const target = resolveQueueTarget(sid, { stateRef, focusRef })
    if (!target) return { ok: true, rows: [], lastFailed: false }
    try {
      const res = await queueList(target)
      return {
        ok: true,
        rows: Array.isArray(res?.rows) ? res.rows : [],
        lastFailed: !!res?.lastFailed,
      }
    } catch (e) {
      return { ok: false, rows: [], lastFailed: false }
    }
  }

  return { peekQueue }
}

// 请**后端**看一眼队列：能起轮就起（起哪条、起几轮由后端决定）。
// priorityId > 0 ⇒ 该队列行优先当队首（用户「停止&插入」指定）。
function useQueuePump(props) {
  const { focusRef, stateRef } = props

  async function pumpQueue(sid, priorityId = 0) {
    const target = resolveQueueTarget(sid, { stateRef, focusRef })
    if (!target) return { ok: false, started: false, running: false }
    try {
      const res = await queuePump({ ...target, priorityId })
      return { ok: true, ...res }
    } catch (e) {
      return { ok: false, started: false, running: false, error: e?.message || String(e) }
    }
  }

  return { pumpQueue }
}

function useQueueCommands(props) {
  const { focusRef, stateRef } = props

  // 入队：返回新行 id（后端回 {ok:true, id}）；失败抛 Error（由调用方 toast）。
  async function enqueueText(sid, text, mid) {
    const target = resolveQueueTarget(sid, { stateRef, focusRef })
    if (!target) throw new Error('当前会话还没有落库，无法入队')
    const res = await queueAdd({ ...target, mid, msgtype: 1, message: text })
    return Number(res?.id) || 0
  }

  // 编辑：覆盖原项文本（不是新增一条）。
  async function updateQueueItem(sid, id, message) {
    const target = resolveQueueTarget(sid, { stateRef, focusRef })
    if (!target) throw new Error('当前会话还没有落库，无法编辑队列项')
    await queueUpdate({ ...target, id, message })
  }

  // 删一条待发项。
  async function deleteQueueItem(sid, id) {
    const target = resolveQueueTarget(sid, { stateRef, focusRef })
    if (!target) throw new Error('当前会话还没有落库，无法删除队列项')
    await queueDelete({ ...target, id })
  }

  // 改标记位：1 = 插入模式（等当前轮结束后作为信息补充并入下一轮）。
  async function setQueueFlag(sid, id, msgflag) {
    const target = resolveQueueTarget(sid, { stateRef, focusRef })
    if (!target) throw new Error('当前会话还没有落库，无法修改队列项')
    await queueSetFlag({ ...target, id, msgflag })
  }

  return { deleteQueueItem, enqueueText, setQueueFlag, updateQueueItem }
}

// —— 面板动作（都作用在**当前会话**的队列上；失败一律 toast，不静默）——
function useQueuePanel(props, commands, store) {
  const { stateRef } = props
  const { deleteQueueItem, setQueueFlag } = commands
  const { refreshQueue, setPendingEdit, setQueueRows } = store

  // 「编辑」：记下正在编辑的队列项（发送时覆盖原项，而不是新增一条）。
  function queueBeginEdit(item) {
    if (!item) return
    const sid = stateRef.current.activeSessionId
    setPendingEdit({ id: item.id, text: item.message || '', sid })
  }

  // 「插入」：改成插入模式（等当前轮结束后作为信息补充并入下一轮上下文）。
  // 🔴 **乐观更新**：后端那次写库要等 SQLite 写锁（现场点了 17.7 秒才生效）⇒
  //    不能等它回来才改界面 ⇒ 用户以为没点上 ⇒ 反复点。
  async function queueInsert(item) {
    const sid = stateRef.current.activeSessionId
    setQueueRows(rows => applyOptimisticInsert(rows, item.id))
    try {
      await setQueueFlag(sid, item.id, QUEUE_FLAG_INSERT)
      await refreshQueue(sid)
      showToast('已标记为插入：它会并进你下一条消息，不单独发送')
    } catch (e) {
      await refreshQueue(sid)
      showToast(`设置插入模式失败：${e?.message || e}`)
    }
  }

  // 「删除」：删掉这条待发项。
  async function queueRemove(item) {
    const sid = stateRef.current.activeSessionId
    try {
      await deleteQueueItem(sid, item.id)
      await refreshQueue(sid)
    } catch (e) {
      showToast(`删除队列项失败：${e?.message || e}`)
    }
  }

  // 放弃编辑（队列项本身不动）。
  function cancelEdit() { setPendingEdit(null) }

  return { cancelEdit, queueBeginEdit, queueInsert, queueRemove }
}

export function useAppQueue(props) {
  const store = useQueueStore(props)
  const peek = useQueuePeek(props)
  const pump = useQueuePump(props)
  const commands = useQueueCommands(props)
  const panel = useQueuePanel(props, commands, store)

  return {
    beginEdit: panel.queueBeginEdit,
    cancelEdit: panel.cancelEdit,
    deleteQueueItem: commands.deleteQueueItem,
    enqueueText: commands.enqueueText,
    pendingEdit: store.pendingEdit,
    peekQueue: peek.peekQueue,
    pumpQueue: pump.pumpQueue,
    queueInsert: panel.queueInsert,
    queueRemove: panel.queueRemove,
    queueRows: store.queueRows,
    refreshQueue: store.refreshQueue,
    setQueueFlag: commands.setQueueFlag,
    setPendingEdit: store.setPendingEdit,
    updateQueueItem: commands.updateQueueItem,
  }
}