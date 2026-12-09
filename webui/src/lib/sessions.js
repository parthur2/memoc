// sessions.js — 多 session chat 的 SessionStore + 工具函数
//   - 创建/销毁都走 cppBridge + C++ SessionRegistry；前端 state 与 C++ 状态一一对应。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md

import {
  bridgeAvailable,
  bridgeCreateSession,
  bridgeDestroySession,
  bridgeListSessions,
  _rejectAllPending,
} from './bridge'
// 侧栏只有一行宽，工具调用 XML（<tool_call>… ）塞进来只会显示成协议标签。
// 与 Conv 共用同一个切分实现（toolCallText.js），免得两处判定漂移。
import { stripToolCalls } from './toolCallText'
// 对话区「每个 round 一个段落」的分段纯函数（正文/思考按轮拆，工具卡按轮归位）。
import { appendBlock, touchBlock, setBlockUsage } from './roundBlocks'
// 增量文本的分块存储 + 惰性 join（流式正文/思考不再每次拼巨串）。
import { pushChunk, textOf } from './chunkText'

// —— ID & 标题工具 ——

// —— ID 生成 ——

// crypto.randomUUID() 在 CEF 154 / Chromium 内置环境中可用；不存在时降级到自实现。
function makeUuid() {
  if (typeof crypto !== 'undefined' && typeof crypto.randomUUID === 'function') {
    return crypto.randomUUID()
  }
  // 兜底：8 字节随机 + 时间戳，拼成 RFC4122-ish 字符串
  const hex = (n) => n.toString(16).padStart(2, '0')
  const r = (a) => {
    if (a && typeof a.getRandomValues === 'function') {
      const b = new Uint8Array(8); a.getRandomValues(b)
      return Array.from(b, hex).join('')
    }
    return Math.floor(Math.random() * 0xffffffff).toString(16).padStart(8, '0')
  }
  const ts = Date.now().toString(16).padStart(12, '0')
  return `${ts.slice(0, 8)}-${ts.slice(8, 12)}-4${r().slice(0, 3)}-${r().slice(0, 4)}-${r()}`
}

// sessionId 带 <windowId>_ 前缀：C++ jsbridge.cpp 已注入 window.__windowId，
// destroyByWindow 的两路前缀匹配（`<wid>_` / 裸 uuid）均可命中。
// __windowId 未注入（0 / undefined）时退化为裸 uuid —— 老协议兜底，行为不比现在差。
export function makeSessionId() {
  const wid = (typeof window !== 'undefined' && window.__windowId) || 0
  const id = makeUuid()
  return wid > 0 ? `${wid}_${id}` : id
}

// 取首条 user 消息前 22 字当标题；没有则回退到默认
export function titleFromSession(session) {
  if (!session) return '新对话'
  if (session.title && session.title.trim()) return session.title.trim()
  const first = (session.messages || []).find((m) => m.role === 'user') || session.messages?.[0]
  if (!first || !textOf(first.content)) return '新对话'
  const t = stripToolCalls(textOf(first.content)).replace(/\s+/g, ' ').trim()
  if (!t) return '新对话'
  return t.length > 22 ? t.slice(0, 22) + '…' : t
}

// 侧栏预览：取最后一条消息做 preview；没有就显示「空对话」
// 同样先剥掉工具调用段 —— 与 titleFromSession 同口径（否则纯工具调用消息会显示一堆标签）。
export function previewFromSession(session) {
  if (!session || !session.messages || session.messages.length === 0) return '新对话'
  const last = session.messages[session.messages.length - 1]
  const t = stripToolCalls(textOf(last?.content)).replace(/\s+/g, ' ').trim()
  if (!t) return '新对话'
  return t.length > 22 ? t.slice(0, 22) + '…' : t
}

// —— ChatSession 工厂 ——

// 消息 id 生成器（模块级单例）—— App.jsx 的 userMsg/assistantMsg 也用它，
// 保证全应用消息 id 唯一（appendDelta / settleMessage 按 id 定位，撞号会写错消息）。
let msgSeq = 0
export function nextMsgId() { return ++msgSeq }
const _now = () => new Date().toLocaleTimeString('zh-CN', { hour12: false })

export function makeSession({ id, title, initial, projectId } = {}) {
  const sid = id || makeSessionId()
  const s = {
    id: sid,
    // 用户没编辑过标题时为空，titleFromSession 回退到首条消息
    title: title || '',
    messages: [],
    typing: false,
    createdAt: Date.now(),
    // 所属项目 id（= 库里 conversationlist.project_id）。
    // 🔴 之前这个字段**根本不存在** ⇒ 待发队列只能回落「当前焦点项目的 project_id」
    //    ⇒ 刷新后焦点还没落定时会按错的 project_id 找库 ⇒ 「该 conversation_id 在本项目下不存在」。
    project_id: projectId === undefined ? null : projectId,
  }
  if (initial) s.messages.push({
    id: ++msgSeq,
    role: 'assistant',
    content: initial,
    time: _now(),
  })
  return s
}

// —— Reducer：管理 sessions 字典 + activeSessionId ——
//
// shape:
//   {
//     sessions: { [sid]: ChatSession },
//     order: [sid, ...],           // 侧栏渲染顺序（按 createdAt 升序）
//     activeSessionId: string|null
//   }
//
// 之所以单拆 order 而不是从 Object.values 推导：让 create / destroy 后侧栏顺序稳定，
// 不会因为 keys 顺序抖动而重排。

export const initialSessionState = {
  sessions: {},
  order: [],
  activeSessionId: null,
}

export function sessionReducer(state, action) {
  switch (action.type) {
    case 'create':
      return applyCreate(state, action)
    case 'destroy':
      return applyDestroy(state, action)
    case 'switch':
      return applySwitch(state, action)
    case 'appendMessage':
      return applyAppendMessage(state, action)
    case 'appendDelta':
      return applyAppendDelta(state, action)
    case 'appendReasoning':
      return applyAppendReasoning(state, action)
    case 'touchRound':
      return applyTouchRound(state, action)
    case 'setRoundUsage':
      return applySetRoundUsage(state, action)
    case 'settleMessage':
      return applySettleMessage(state, action)
    case 'removeMessage':
      return applyRemoveMessage(state, action)
    case 'hydrateMessages':
      return applyHydrateMessages(state, action)
    case 'mergeMessages':
      return applyMergeMessages(state, action)
    case 'prependMessages':
      return applyPrependMessages(state, action)
    case 'setTyping':
      return applySetTyping(state, action)
    case 'setStopping':
      return applySetStopping(state, action)
    case 'rename':
      return applyRename(state, action)
    case 'setSessionProject':
      return applySetSessionProject(state, action)
    default:
      return state
  }
}

// —— Reducer 各 case 的处理体（一个 case 一个函数；reducer 只做分派）——

// 建会话：已存在则幂等不动（不覆盖旧会话）。
function applyCreate(state, action) {
    const { session, makeActive } = action
    // 幂等：已存在就不动
    if (state.sessions[session.id]) return state
    return {
      sessions: { ...state.sessions, [session.id]: session },
      order: [...state.order, session.id],
      activeSessionId: makeActive ? session.id : state.activeSessionId,
    }
}

// 删会话：本地删行 + 侧栏顺序重排；删的是当前会话时切到下一个。
function applyDestroy(state, action) {
    const { sid } = action
    if (!state.sessions[sid]) return state
    const sessions = { ...state.sessions }
    delete sessions[sid]
    const order = state.order.filter((x) => x !== sid)
    let activeSessionId = state.activeSessionId
    if (activeSessionId === sid) {
      // 切到下一个（保持原本顺序）；没有就置空
      activeSessionId = order[0] || null
    }
    return { sessions, order, activeSessionId }
}

// 切当前会话。
function applySwitch(state, action) {
    const { sid } = action
    if (!state.sessions[sid]) return state
    return { ...state, activeSessionId: sid }
}

// 追加一条完整消息。
function applyAppendMessage(state, action) {
    // { sid, message }
    const { sid, message } = action
    const s = state.sessions[sid]
    if (!s) return state
    const updated = { ...s, messages: [...s.messages, message] }
    return { ...state, sessions: { ...state.sessions, [sid]: updated } }
}

// 流式正文增量 append（按轮分段，见 lib/roundBlocks.js）。
function applyAppendDelta(state, action) {
    // { sid, messageId, delta, round? } —— 流式 token 增量 append
    // round = 该增量所属的执行轮（uipc content 事件带 r）⇒ 正文按轮分段，
    // 工具卡才能回到它发生的那一轮（见 lib/roundBlocks.js）。缺 r ⇒ 并入最后一块。
    const { sid, messageId, delta, round } = action
    const s = state.sessions[sid]
    if (!s || !delta) return state
    const idx = s.messages.findIndex((m) => m.id === messageId)
    if (idx < 0) return state
    const msgs = s.messages.slice()
    msgs[idx] = {
      ...msgs[idx],
      content: pushChunk(msgs[idx].content, delta),
      rounds: appendBlock(msgs[idx].rounds, round, 'text', delta),
    }
    return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages: msgs } } }
}

// 流式思考增量 append（附到同一条助手消息上，与正文并行累加）。
function applyAppendReasoning(state, action) {
    // { sid, messageId, delta, round? } —— 思考（reasoning 事件）增量，附到**同一条**助手消息上
    // （与 content 并行累加）。Conv 据此渲染「默认折叠」的思考块。
    // 与 appendDelta 分开：两者互不覆盖（同一助手气泡：正文在 content、思考在 reasoning）。
    // round 同 appendDelta：思考也按轮分段。
    const { sid, messageId, delta, round } = action
    const s = state.sessions[sid]
    if (!s || !delta) return state
    const idx = s.messages.findIndex((m) => m.id === messageId)
    if (idx < 0) return state
    const msgs = s.messages.slice()
    msgs[idx] = {
      ...msgs[idx],
      reasoning: pushChunk(msgs[idx].reasoning || '', delta),
      rounds: appendBlock(msgs[idx].rounds, round, 'reasoning', delta),
    }
    return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages: msgs } } }
}

// 该轮只有工具调用、没有正文/思考时建一个空轮块，让工具卡有位置。
function applyTouchRound(state, action) {
    // { sid, messageId, round } —— 该轮只有工具调用、没有正文/思考时建一个空轮块，
    // 让工具卡有位置（否则那一轮的工具卡无处可挂，只能堆到最后）。
    const { sid, messageId, round } = action
    const s = state.sessions[sid]
    if (!s) return state
    const idx = s.messages.findIndex((m) => m.id === messageId)
    if (idx < 0) return state
    const msgs = s.messages.slice()
    const next = touchBlock(msgs[idx].rounds, round)
    if (next === msgs[idx].rounds) return state
    msgs[idx] = { ...msgs[idx], rounds: next }
    return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages: msgs } } }
}

// 写该轮的 token 用量明细（JSON 原文）。
function applySetRoundUsage(state, action) {
    // { sid, messageId, round, usage } —— 写该轮的 token 用量明细（JSON 原文）。
    // 来源：uipc round 事件（phase=end）带的 usage 字段 = 该轮刚落库的 roundlist.usage 同一份。
    // 作用：对话区轮次徽标显示「本轮上下文占用」（实际占用 / 模型上下文上限）。
    const { sid, messageId, round, usage } = action
    const s = state.sessions[sid]
    if (!s || !usage) return state
    const idx = s.messages.findIndex((m) => m.id === messageId)
    if (idx < 0) return state
    const msgs = s.messages.slice()
    const next = setBlockUsage(msgs[idx].rounds, round, usage)
    if (next === msgs[idx].rounds) return state
    msgs[idx] = { ...msgs[idx], rounds: next }
    return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages: msgs } } }
}

// done 收口：用最终内容覆盖末轮正文，轮块结构保留。
function applySettleMessage(state, action) {
    // { sid, messageId, content } —— done 收口：用**最终内容**覆盖**末轮**正文，轮块结构保留。
    //
    // 🔴 为什么只覆盖末轮（用户 2026-10-21 报障：工具卡全堆在对话最下面）：
    //   后端 finish 事件 / done 回包的正文 = `assistant_stream_text` = **末轮正文**
    //   （事件流累加器每轮清空，见 src/midware/_util/midware.h 的字段注释），
    //   而前端已流出的是**全轮拼接**（每轮增量都进同一条消息）⇒ 末轮不是全轮的续写
    //   ⇒ 收口必然走「不一致」分支。
    //   此时若把 rounds 清空，助手消息退回「整条正文一段」的渲染 ⇒ 每张工具卡都失去
    //   所属轮号（coveredRounds 覆盖不到）⇒ 全被当成孤儿（没有轮块可挂）。
    //   正确口径：最终内容就是**末轮**的正文 ⇒ 覆盖最后一个轮块，前面的轮块原样保留
    //   （工具卡的归属不受影响），与历史回放（roundlist 逐轮正文）口径一致。
    //   没有轮块（协议没带轮号 / 老数据）⇒ 整条覆盖（老口径）。
    const { sid, messageId, content } = action
    const s = state.sessions[sid]
    if (!s) return state
    const idx = s.messages.findIndex((m) => m.id === messageId)
    if (idx < 0) return state
    const msgs = s.messages.slice()
    const cur = msgs[idx]
    const rounds = Array.isArray(cur.rounds) ? cur.rounds : []
    if (!rounds.length) {
      msgs[idx] = { ...cur, content }
      return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages: msgs } } }
    }
    const last = rounds.length - 1
    // live=false：收口后不再有思考增量（否则末轮的动态图标会一直转）。
    const nextRounds = rounds.map((b, i) => (i === last ? { ...b, text: content, live: false } : b))
    // 整条正文 = 各轮正文顺次拼接（与历史回放同口径：live 看到的 == 重开看到的）。
    const nextContent = nextRounds.map((b) => textOf(b.text)).join('')
    msgs[idx] = { ...cur, content: nextContent, rounds: nextRounds }
    return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages: msgs } } }
}

// 丢弃流式占位空消息（本地命令路径）。
function applyRemoveMessage(state, action) {
    // { sid, messageId } —— 丢弃流式占位空消息（本地命令路径）
    const { sid, messageId } = action
    const s = state.sessions[sid]
    if (!s) return state
    const msgs = s.messages.filter((m) => m.id !== messageId)
    if (msgs.length === s.messages.length) return state
    return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages: msgs } } }
}

// 从库里拉回的历史消息整体覆盖（本地是空壳时）。
function applyHydrateMessages(state, action) {
    // { sid, messages, hasMore } —— 从库里（load_session_history）拉回的历史，整体覆盖。
    // 只在「本地是空壳」时用（Rail 点开一个还没在本会话里加载过的库会话）。
    // hasMore（v1.15.8）：库里还有没有更早的消息（Conv 顶部「加载更早」按钮的显隐真源）。
    const { sid, messages, hasMore } = action
    const s = state.sessions[sid]
    if (!s) return state
    return { ...state, sessions: { ...state.sessions,
      [sid]: { ...s, messages: messages || [], histHasMore: !!hasMore } } }
}

// 切回会话时把库里的最新一页与本地消息对账合并（不删本地未落库的消息）。
function applyMergeMessages(state, action) {
    // { sid, messages } —— 切回会话时用库里的最新一页与本地消息**对账合并**（不删本地未落库的消息）。
    // 与 hydrateMessages 的区别：hydrateMessages 是「本地是空壳 ⇒ 整体覆盖」；
    //   mergeMessages 是「本地已有内容 ⇒ 只补/改，不丢」⇒ 切走期间落库的最终稿能补回本地。
    const { sid, messages } = action
    const s = state.sessions[sid]
    if (!s || !messages) return state
    return { ...state, sessions: { ...state.sessions, [sid]: { ...s, messages } } }
}

// 顶部翻页：把更早的一批历史插到 messages 头部。
function applyPrependMessages(state, action) {
    // { sid, messages, hasMore } —— 顶部翻页：把更早的一批历史插到 messages 头部
    // （v1.15.8；滚动位置的视觉保持由 Conv 负责，reducer 只管数据）。
    // messages 为空 = 后端判定没有更早的了 → 只收掉 hasMore（不插数据），
    // 否则 Conv 会在下次滚顶时再次请求，形成死循环。
    const { sid, messages, hasMore } = action
    const s = state.sessions[sid]
    if (!s) return state
    if (!messages?.length) {
      if (!s.histHasMore && !hasMore) return state
      return { ...state, sessions: { ...state.sessions, [sid]: { ...s, histHasMore: !!hasMore } } }
    }
    return { ...state, sessions: { ...state.sessions,
      [sid]: { ...s, messages: [...messages, ...s.messages], histHasMore: !!hasMore } } }
}

// 置 typing 标志（正在输入中）。
// 🔴 typing 一变 ⇒ 「正在中断…」态同时结束（新一轮开始，或本轮收口）。
function applySetTyping(state, action) {
    const { sid, typing } = action
    const s = state.sessions[sid]
    if (!s) return state
    const updated = { ...s, typing: !!typing, stopping: false }
    return { ...state, sessions: { ...state.sessions, [sid]: updated } }
}

// 置「正在中断…」标志（用户点了中断、等后端把当前步骤收尾）。
// 🔴 为什么要有：后端取消是协作式的（要等当前那次模型往返收尾）⇒ 点完不给反馈，
//    用户以为没点上 ⇒ 反复点。给一个明确的「正在中断…」态。
function applySetStopping(state, action) {
    const { sid, stopping } = action
    const s = state.sessions[sid]
    if (!s) return state
    if (!!s.stopping === !!stopping) return state
    const updated = { ...s, stopping: !!stopping }
    return { ...state, sessions: { ...state.sessions, [sid]: updated } }
}

// 改会话标题。
function applyRename(state, action) {
    const { sid, title } = action
    const s = state.sessions[sid]
    if (!s) return state
    const updated = { ...s, title }
    return { ...state, sessions: { ...state.sessions, [sid]: updated } }
}

// 补会话的所属项目 id（= 库里 conversationlist.project_id）。
// 用途：待发队列按**会话自己的项目**找库，不再靠「当前焦点项目」回落（刷新后会落空）。
function applySetSessionProject(state, action) {
    const { sid, projectId } = action
    const s = state.sessions[sid]
    if (!s) return state
    if (projectId === undefined || projectId === null) return state
    if (s.project_id === projectId) return state
    const updated = { ...s, project_id: projectId }
    return { ...state, sessions: { ...state.sessions, [sid]: updated } }
}


// —— 副作用层（hook helpers）——
//
// App.jsx 里通常是：
//   const [state, dispatch] = useReducer(sessionReducer, initialSessionState)
//   ...
//   await createSession({ dispatch, state, makeActive: true })
//   await destroySession({ dispatch, state, sid })
//
// 把 dispatch 和 state 一起传进来，方便 helper 内部 dispatch 后再读最新 state。

// 创建一个 session —— 同时通知 C++ SessionRegistry。
// 失败（cppBridge 不可用 / C++ 报错）也允许本地创建，方便浏览器预览。
export async function createSession({ dispatch, state, makeActive = true, initialMessage } = {}) {
  const session = makeSession({ initial: initialMessage })
  // 本地先入 —— 即便 C++ 不可用，侧栏也能立刻看到，体验不卡
  dispatch({ type: 'create', session, makeActive })
  if (bridgeAvailable()) {
    try {
      await bridgeCreateSession(session.id)
    } catch (e) {
      // C++ 失败不阻断本地创建；console 留个日志即可
      // eslint-disable-next-line no-console
      console.warn('[sessions] C++ create_session 失败（不影响本地）:', e?.message)
    }
  }
  return session.id
}

// 销毁一个 session —— 通知 C++，清理本地 pending，本地 state 删除。
export async function destroySession({ dispatch, state, sid }) {
  if (!sid || !state.sessions[sid]) return
  // 先 reject 该 session 所有 pending 请求（避免之后回包找不到 resolver 而泄漏）
  _rejectAllPending(sid, `session ${sid} destroyed`)
  if (bridgeAvailable()) {
    try {
      await bridgeDestroySession(sid)
    } catch (e) {
      // eslint-disable-next-line no-console
      console.warn('[sessions] C++ destroy_session 失败（仍清理本地）:', e?.message)
    }
  }
  dispatch({ type: 'destroy', sid })
}

// 切换 active
export function switchSession({ dispatch, sid }) {
  dispatch({ type: 'switch', sid })
}

// 启动时拉一次 C++ 端的列表 —— 把已存在的 session 在前端 state 里复活（仅留占位）。
// 注意：这一步不强求成功；浏览器预览或 C++ 不可用时直接忽略。
export async function hydrateFromServer({ dispatch }) {
  if (!bridgeAvailable()) return
  try {
    const res = await bridgeListSessions('__bootstrap__')
    // 不强行覆盖本地 state —— C++ 列表里的 task 字段我们暂不同步到 messages。
    // 这里只在 console 留个观察窗口，便于联调。
    // eslint-disable-next-line no-console
    console.info('[sessions] C++ list_sessions 返回:', res?.sessions?.length ?? 0, '条')
  } catch (_e) { /* ignore */ }
}
