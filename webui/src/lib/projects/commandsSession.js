// projects/commandsSession.js —— 会话命令（list_sessions_db / load_session_* / 草稿 / 选模型）。
// 真源在后端：project_bridge 的命令表；前端只做参数搬运 + dispatch 状态。
// 失败一律 throwIfFailed 抛出（带 C++ 回的 msg），由调用方弹 toast。

import { mockBridge } from './mock'
import { callOrMock, throwIfFailed, HEAVY_LOAD_TIMEOUT_MS } from './commandsBase'

// 后端命令名: list_sessions_db { project_id }（第 5 参传 '__global__' 哨兵）
export async function listSessionsDb({ dispatch, projectId }) {
  const res = await callOrMock('list_sessions_db', { project_id: projectId },
    () => mockBridge.list_sessions_db({ projectId }), HEAVY_LOAD_TIMEOUT_MS)
  throwIfFailed(res, 'list_sessions_db')
  const sessions = Array.isArray(res) ? res : (res && res.sessions) || []
  dispatch({ type: 'session/list', projectId, sessions })
  return sessions
}

// 后端命令名: delete_session { project_id, conversation_id }（第 5 参传 '__global__' 哨兵）
// ⚠ 比契约多传了 project_id —— 契约只写了 conversation_id，但后端要 (project_id, cid) 才能
//    一步定位到库行（conversation_id 只在 project.db 内 UNIQUE）。见 doc 的 D12。
export async function deleteSession({ dispatch, projectId, conversationId }) {
  // 真删：该会话在 6 张表里的行全部消失 —— conversationlist 会话行 + messagelist / roundlist /
  // toolcalls / oplogs / subagentlist（子表先删、会话行最后删；不留软删标记、无可恢复副本）。
  const res = await callOrMock('delete_session',
    { project_id: projectId, conversation_id: conversationId },
    () => mockBridge.delete_session({ conversationId }))
  throwIfFailed(res, 'delete_session')
  dispatch({ type: 'session/delete', projectId, conversationId })
}

// 后端命令名: rename_session { project_id, conversation_id, title }（第 5 参传 '__global__' 哨兵）
// 用户手改标题 → 库内 title_locked=1（之后不再被自动标题覆盖）。同上，多传 project_id 见 D12。
export async function renameSession({ dispatch, projectId, conversationId, title }) {
  const res = await callOrMock('rename_session',
    { project_id: projectId, conversation_id: conversationId, title },
    () => mockBridge.rename_session({ conversationId, title }))
  throwIfFailed(res, 'rename_session')
  dispatch({ type: 'session/rename', projectId, conversationId, title })
}

// 后端命令名: create_session_in_project { project_id, conversation_id, title? }（哨兵同上）
// —— Rail 项目行「＋」：在**用户选定**的项目下建会话行（D12②）。会话**真落库**。
// 🔴 conversationId 必须由调用方传入，且与 App 的 session store 用**同一个** id
export async function createSessionInProject({ dispatch, projectId, conversationId, title }) {
  //    （sessions.js::makeSessionId 的 `<wid>_<uuid>`）—— 否则点开该会话时 chat_start 带的是
  //    另一个 sid，同一会话在库里落成两行。见文件头 D12 ② 的说明。
  // 后端回**整行** session（agent_name / cwd / created_at 等只有库里有真值），不在前端编。
  const res = await callOrMock('create_session_in_project',
    { project_id: projectId, conversation_id: conversationId, title },
    () => mockBridge.create_session_in_project({ projectId, conversationId, title }))
  throwIfFailed(res, 'create_session_in_project')
  const session = res.session || res
  dispatch({ type: 'session/add', projectId, session })
  return session
}

// 后端命令名: load_session_history { project_id, conversation_id, max_turns?, max_msgs?, before_id? }
//   · maxMsgs > 0 → 分页口径（v1.15.8）：beforeId<=0 = 最新一页，>0 = 更早一页；
//   · 🔴 **不再返回 tasksteps**：任务步骤有独立薄命令 load_session_tasksteps（见下），
export async function loadSessionHistory({ projectId, conversationId, maxTurns, maxMsgs, beforeId }) {
  const res = await callOrMock('load_session_history',
    { project_id: projectId, conversation_id: conversationId,
      max_turns: maxTurns, max_msgs: maxMsgs, before_id: beforeId },
    () => mockBridge.load_session_history({ projectId, conversationId, maxMsgs, beforeId }),
    HEAVY_LOAD_TIMEOUT_MS)
  throwIfFailed(res, 'load_session_history')
  return {
    messages: Array.isArray(res.messages) ? res.messages : [],
    hasMore: !!res.has_more,
  }
}

// 后端命令名: load_session_logs { project_id, conversation_id, types?, max? }（哨兵同上）
// types 缺省 ["tool","mcp"]；max 缺省 0=不限。会话不存在 → throw（err.reason === 'not_found'）。
// 调用方（App 的 onOpenSession）失败静默 —— 工具行是增强，绝不挡住会话打开。
export async function loadSessionLogs({ projectId, conversationId, types, max } = {}) {
  // —— 点开会话时把该会话的工具/日志行（toolcalls / roundlist）拉回来，恢复**工具执行行**（切走再切回不丢）。
  // 返回 [{ round, ts_ms, log_type, content, status, seq }]（后端按 ts_ms,id 升序）。
  const res = await callOrMock('load_session_logs',
    { project_id: projectId, conversation_id: conversationId, types, max },
    () => mockBridge.load_session_logs({ projectId, conversationId }),
    HEAVY_LOAD_TIMEOUT_MS)
  throwIfFailed(res, 'load_session_logs')
  return Array.isArray(res.logs) ? res.logs : []
}

// 后端命令名: load_session_subagents { project_id, conversation_id }（哨兵同上）
// —— 会话历史里的**子 Agent 对话**（调度工具卡里那段记录）；每个子 Agent 自带「谁派生了它」。
// 调用方（App 的 onOpenSession）失败静默 —— 子 Agent 历史是增强，绝不挡住会话打开。
export async function loadSessionSubagents({ projectId, conversationId } = {}) {
  // 返回 { agents: [ { subid, title, runstatus, status_text, alert, parent_toolcall_id, rounds: [...] } ] }；
  // 会话不存在 → throw（reason === 'not_found'）。
  const res = await callOrMock('load_session_subagents',
    { project_id: projectId, conversation_id: conversationId },
    () => mockBridge.load_session_subagents({ projectId, conversationId }),
    HEAVY_LOAD_TIMEOUT_MS)
  throwIfFailed(res, 'load_session_subagents')
  return { agents: Array.isArray(res.agents) ? res.agents : [] }
}

// 后端命令名: load_session_tree { project_id, conversation_id }（哨兵同上）
// —— Z2「日志」页层级视图的数据源：一次拉回**消息 → 轮次 → 工具 + 运行事件**（保留父子关系）。
// 调用方（App 的 onOpenSession）失败静默 —— 日志树是增强，绝不挡住会话打开。
export async function loadSessionTree({ projectId, conversationId } = {}) {
  // 与 load_session_logs 的区别：那条把四张表拍平成统一流（父子已丢）⇒ 页面看不出
  //   「哪条消息的哪一轮的哪个工具」。
  // 返回 { messages[], rounds[], tools[], events[] }；会话不存在 → throw（reason === 'not_found'）。
  const res = await callOrMock('load_session_tree',
    { project_id: projectId, conversation_id: conversationId },
    () => mockBridge.load_session_tree({ projectId, conversationId }),
    HEAVY_LOAD_TIMEOUT_MS)
  throwIfFailed(res, 'load_session_tree')
  return {
    messages: Array.isArray(res.messages) ? res.messages : [],
    rounds: Array.isArray(res.rounds) ? res.rounds : [],
    tools: Array.isArray(res.tools) ? res.tools : [],
    events: Array.isArray(res.events) ? res.events : [],
    // 模型库的上下文上限（占用百分比的第三级兜底；0 = 模型库没填 = 未知）。
    // 🔴 键名与后端回包**同名**（context_window）—— lib/logTree.js 直接读它。
    context_window: Number(res.context_window) || 0,
  }
}

// 后端命令名: load_session_msgdetail { project_id, conversation_id, message_id }（哨兵同上）
// —— 日志页「方框区」的数据源：按 msg_id 返回该消息的 roundlist + subagentlist（归属 / token 合计 / 告警**都在后端算好** ⇒ 前端只渲染）。
// 调用方（LogPage 点左栏消息时）失败静默 —— 方框区取不到只显示空态，不挡住会话打开。
export async function loadSessionMsgDetail({ projectId, conversationId, messageId } = {}) {
  // 返回 { message, rounds[], agents[] }；消息不存在 → throw（reason === 'not_found'）。
  const res = await callOrMock('load_session_msgdetail',
    { project_id: projectId, conversation_id: conversationId, message_id: messageId },
    () => mockBridge.load_session_msgdetail({ projectId, conversationId, messageId }),
    HEAVY_LOAD_TIMEOUT_MS)
  throwIfFailed(res, 'load_session_msgdetail')
  return {
    message: res.message || null,
    rounds: Array.isArray(res.rounds) ? res.rounds : [],
    agents: Array.isArray(res.agents) ? res.agents : [],
  }
}

// 后端命令名: load_session_tasksteps { project_id, conversation_id }（哨兵同上）
// —— 「任务步骤」面板的**唯一数据源**：该会话最新一份非空 messagelist.tasksteps 原文
// 调用方（App 的 onOpenSession）失败静默 —— 步骤清单是增强，绝不挡住会话打开。
export async function loadSessionTaskSteps({ projectId, conversationId } = {}) {
  //   （`<section tp=tasksteps>…</section>`；该会话从未产出过 → 空串）。
  // 与 load_session_history 顶层的 tasksteps 同口径（后端同一个 session_store::latestTaskSteps），
  // 但只读一行、不拉历史正文 —— 打开会话的「快路径」（内存里已有该会话条目）只想要步骤清单。
  const res = await callOrMock('load_session_tasksteps',
    { project_id: projectId, conversation_id: conversationId },
    () => mockBridge.load_session_tasksteps({ projectId, conversationId }),
    HEAVY_LOAD_TIMEOUT_MS)
  throwIfFailed(res, 'load_session_tasksteps')
  return { tasksteps: typeof res.tasksteps === 'string' ? res.tasksteps : '' }
}

// 后端命令名: clear_inbox { }（哨兵同上）
// —— 清空「未指定项目」（pid=0 = inbox，落 <root>/<wsId>/0/project.db）的全部会话。
// 前端清空本地 sessionsByProject[0]（project 行不存在，session_count 维护自然跳过）。
export async function clearInbox({ dispatch }) {
  // 后端逐条真删（会话行 + messagelist / roundlist / toolcalls / oplogs / subagentlist 一起删，
  // 含旧版软删残留 is_delete=1 的会话与其数据），回 { ok, deleted, failed }。
  const res = await callOrMock('clear_inbox', {}, () => ({ ok: true, deleted: 0, failed: 0 }))
  throwIfFailed(res, 'clear_inbox')
  dispatch({ type: 'session/list', projectId: 0, sessions: [] })
  return res
}

// 后端命令名: save_session_draft { project_id, conversation_id, text, images[], attachments[] }
// —— Composer 未发送的输入落 conversationlist.config.$.composer（不新增列、不刷 lastupdate）。
// 三项全空 ⇒ 后端删掉 $.composer 键（不是写一个空对象）。附件只传能跨进程的三个字段。
export async function saveSessionDraft({ projectId, conversationId, draft }) {
  // 失败**不抛**给用户看：草稿是便利数据，写失败只留 console（drafts.js 统一处理）。
  const text = (draft && draft.text) || ''
  const images = Array.isArray(draft?.images) ? draft.images : []
  const attachments = (Array.isArray(draft?.attachments) ? draft.attachments : []).map((a) => ({
    name: a.name || '',
    path: a.path || '',
    size: Number(a.size) || 0,
  }))
  const pastes = (Array.isArray(draft?.pastes) ? draft.pastes : []).map((p) => ({
    kind: p.kind === 'img' ? 'img' : 'text',
    name: p.name || '',
    path: p.path || '',
    size: Number(p.size) || 0,
    text: p.text || '',
  }))
  return callOrMock('save_session_draft',
    { project_id: projectId ?? 0, conversation_id: conversationId,
      text, images, attachments, pastes },
    () => ({ ok: true, saved: false }))
}

// 后端命令名: load_session_draft { project_id, conversation_id }
// → { text, images[], attachments[{name,path,size}], model_id(模型行主键 mid) }
// 会话不存在 ⇒ throw（err.reason === 'not_found'）；草稿缺失 ⇒ 空草稿 + ok:true。
export async function loadSessionDraft({ projectId, conversationId }) {
  const res = await callOrMock('load_session_draft',
    { project_id: projectId ?? 0, conversation_id: conversationId },
    () => ({ ok: true, text: '', images: [], attachments: [], model_id: 0 }))
  throwIfFailed(res, 'load_session_draft')
  return {
    text: typeof res.text === 'string' ? res.text : '',
    images: Array.isArray(res.images) ? res.images : [],
    attachments: Array.isArray(res.attachments) ? res.attachments : [],
    // 🔴 = 模型行主键 mid（整数）
    model_id: Number(res.model_id) || 0,
  }
}

// 后端命令名: set_session_model { project_id, conversation_id, model_ref }
// —— 本会话选中的模型落库（config.$.model_id = 模型行主键 mid；0 = 回落模型库全局默认）。
// 与草稿分开：选模型是一次离散动作，没有防抖需求，失败也只留痕（不挡用户继续发消息）。
export async function setSessionModel({ projectId, conversationId, modelId }) {
  const mid = Number(modelId) || 0
  const res = await callOrMock('set_session_model',
    { project_id: projectId ?? 0, conversation_id: conversationId, model_ref: mid },
    () => ({ ok: true, model_id: mid }))
  throwIfFailed(res, 'set_session_model')
  return res
}
