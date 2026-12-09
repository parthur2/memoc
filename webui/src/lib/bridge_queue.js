// webui/src/lib/bridge_queue.js —— 会话级用户消息队列（queue_*）的桥命令封装。
// 六个命令都是「项目桥」形态：第 2 参 = JSON 对象、第 5 参 = '__global__' 哨兵（与 load_session_history 同口径）。
// conversation_id = 会话的 TEXT sid（后端自己解析成库里的会话行）；mid = models.mid（模型行主键整数）。

import { bridgeAvailable, callGlobalBridge } from './bridge_core'

// 队列行的 msgflag：0 = 普通排队待发；1 = 插入模式（并入下一轮上下文，不落 messagelist）。
export const QUEUE_FLAG_NORMAL = 0
export const QUEUE_FLAG_INSERT = 1

// ok:false 是业务态 ⇒ 转成 Error 抛出（调用方 catch 后 toast），不静默吞。
function throwIfFailed(res, cmd) {
  if (res && typeof res === 'object' && res.ok === false) {
    throw new Error(res.msg || `${cmd} 失败`)
  }
  return res
}

// 桥不可用 ⇒ 直接 reject（浏览器预览下队列功能整体不可用，调用方如实报错）。
function callQueue(cmd, params) {
  if (!bridgeAvailable()) {
    return Promise.reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
  }
  return callGlobalBridge(cmd, params)
}

// queue_add {project_id, conversation_id, mid, msgtype, message} → {ok:true, id:<队列行id>}
export async function queueAdd({ projectId, conversationId, mid, msgtype = 1, message }) {
  const res = await callQueue('queue_add', {
    project_id: projectId,
    conversation_id: conversationId,
    mid: Number(mid) || 0,
    msgtype,
    message: String(message == null ? '' : message),
  })
  throwIfFailed(res, 'queue_add')
  return res
}

// queue_list {project_id, conversation_id} → {ok:true, rows:[...], last_failed}
// last_failed：上次收口是不是失败（LLM 调用失败等）⇒ 队列消费闸门开着。
export async function queueList({ projectId, conversationId }) {
  const res = await callQueue('queue_list', {
    project_id: projectId,
    conversation_id: conversationId,
  })
  throwIfFailed(res, 'queue_list')
  return {
    rows: Array.isArray(res && res.rows) ? res.rows : [],
    lastFailed: !!(res && res.last_failed),
  }
}

// queue_update {project_id, conversation_id, id, message} —— 编辑（覆盖原项文本，不是新增一条）。
export async function queueUpdate({ projectId, conversationId, id, message }) {
  const res = await callQueue('queue_update', {
    project_id: projectId,
    conversation_id: conversationId,
    id,
    message: String(message == null ? '' : message),
  })
  throwIfFailed(res, 'queue_update')
  return res
}

// queue_delete {project_id, conversation_id, id} —— 删一条待发项。
export async function queueDelete({ projectId, conversationId, id }) {
  const res = await callQueue('queue_delete', {
    project_id: projectId,
    conversation_id: conversationId,
    id,
  })
  throwIfFailed(res, 'queue_delete')
  return res
}

// queue_set_flag {project_id, conversation_id, id, msgflag} —— 0 普通待发 / 1 插入模式。
export async function queueSetFlag({ projectId, conversationId, id, msgflag }) {
  const res = await callQueue('queue_set_flag', {
    project_id: projectId,
    conversation_id: conversationId,
    id,
    msgflag: Number(msgflag) || 0,
  })
  throwIfFailed(res, 'queue_set_flag')
  return res
}

// queue_take {project_id, conversation_id} —— **只读窥探**（不删行）。
// 🔴 前提（与后端 project_bridge_queue.cpp 同口径）：**队首没有普通项时，
//    ids 与 inserts 也全为空** —— 插入项要等下一轮才有地方并入，不单独起轮。
export async function queueTake({ projectId, conversationId }) {
  // 返回 { ids, message, mid, msgtype, inserts }：
  //   · message = 队首**普通项**（msgflag=0）的文本；没有普通项时为空串；
  //   · ids    = 队首普通项 + 全部插入项（msgflag=1）的行 id（后端在本轮跑起来后删这些行）；
  //   · inserts= 全部插入项的文本（多条用换行分隔）—— 本轮并入上下文的信息补充。
  const res = await callQueue('queue_take', {
    project_id: projectId,
    conversation_id: conversationId,
  })
  throwIfFailed(res, 'queue_take')
  return {
    ids: Array.isArray(res && res.ids) ? res.ids : [],
    message: typeof (res && res.message) === 'string' ? res.message : '',
    mid: Number(res && res.mid) || 0,
    msgtype: Number(res && res.msgtype) || 1,
    inserts: typeof (res && res.inserts) === 'string' ? res.inserts : '',
  }
}

// queue_pump {project_id, conversation_id, priority_id?} → {ok:true, started, running}
// 请**后端**看一眼这个会话的队列：能起轮就起（起哪条、起几轮全由后端决定）。
//   started = 本次真的起了新一轮；running = 当前有一轮在跑；priority_id > 0 ⇒ 该行优先当队首。
export async function queuePump({ projectId, conversationId, priorityId = 0 }) {
  const res = await callQueue('queue_pump', {
    project_id: projectId,
    conversation_id: conversationId,
    priority_id: Number(priorityId) || 0,
  })
  throwIfFailed(res, 'queue_pump')
  return {
    started: !!(res && res.started),
    running: !!(res && res.running),
  }
}
