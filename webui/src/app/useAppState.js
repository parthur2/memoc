// webui/src/app/useAppState.js —— 壳体状态 / 会话 store / home store / 草稿槽 / 模型下拉源。
// 从 App.jsx 拆出（单文件 30KB 红线）：函数体逐行原样搬，外部依赖靠签名解构注入。

import { useCallback, useEffect, useReducer, useRef, useState } from 'react'
import { sessionReducer, initialSessionState } from '../lib/sessions'
import { projectReducer, initialProjectState } from '../lib/projects'
// Composer 草稿（每会话：文本 / 附件 / 图片）的持久化侧：防抖落库、切会话前 flush、开库读回。
// 真源 = conversationlist.config.$.composer（见 lib/drafts.js 文件头）。
import { emptyDraft } from '../lib/drafts'
import {
  queueDelta as queueDeltaImpl,
  closeStream as closeStreamImpl,
  streamAcc as streamAccImpl,
} from '../lib/streamBuffer'
// Z5 模型下拉：可选项来自模型库（registry.db），口径见 providerApi.chatModelsOf 的注释。
// MODELS_CHANGED_EVENT = 设置页写库后的跨组件广播（统一通知机制），见 providerApi 的同名注释。
import { providerApi, chatModelsOf, defaultChatModel, MODELS_CHANGED_EVENT } from '../lib/providerApi'

// 辅助区（AuxPane）默认打开哪个工具页签。
// 🔴 v1.34.3：默认由「项目浏览」改为**「任务步骤」**（用户 2026-10-22 要求）。
//   理由与枚举见 lib/auxTools.js（那里是唯一真源，闸门也直接 import 它）。
// 🔴 2026-11-01：页签条**默认只显示**「任务步骤」，其余四个从 Z7 图标轨道点开；
//   auxTabs = 已打开的页签集合，auxTool = 其中当前激活的那个。
import { AUX_DEFAULT_TOOL, AUX_DEFAULT_OPEN } from '../lib/auxTools'

// 壳体状态 / 会话 store / home store / 草稿槽 / 模型下拉源的装配层。
export function useAppState() {
  const shell = useShellState()
  const session = useSessionStore()
  const focus = useFocusState()
  const drafts = useDraftSlots(session.stateRef, focus.focusRef)
  const models = useModelOptions()
  const home = useHomeStore()
  const streams = useStreamBuffers(session.dispatch)

  return {
    ...shell,
    ...session,
    ...focus,
    ...drafts,
    ...models,
    ...home,
    ...streams,
  }
}

// 壳体状态（Z-app / 布局 / 分栏 / 页签）。
function useShellState() {
  // ---- 壳体状态（Z-app / 布局 / 分栏 / 页签）----
  // zone.scss 默认档；data-theme 由用户切换
  const [theme, setTheme] = useState('dark')
  // Z2 两页
  const [page, setPage] = useState('chat')
  // schema 事件报的对端协议版本（0 = 未收到）
  const [proto, setProto] = useState(0)
  // Z3R 辅助区显隐唯一开关 = auxOpen（无独立 split state）。
  // Z0 显示/隐藏（要么 268 要么 0）
  const [railOpen, setRailOpen] = useState(true)
  const aux = useAuxState()
  const [compact, setCompact] = useState(false)
  // <600px 自动收 Z0（与 compact/900 独立；宽度恢复后用户此前的 railOpen 意图照旧生效）
  const [railNarrow, setRailNarrow] = useState(false)
  const [traceCollapsed, setTraceCollapsed] = useState(false)
  const [logFilter, setLogFilter] = useState('all')
  const [activeRound, setActiveRound] = useState(null)
  const [procOpen, setProcOpen] = useState(false)
  // 语言与版本浮层（Z7 轨道「语言与版本」入口）
  const [runtimeOpen, setRuntimeOpen] = useState(false)
  // 命令面板浮层（Ctrl+K / AppBar）
  const [cmdOpen, setCmdOpen] = useState(false)
  // 设置浮层（AppBar / 命令面板）
  const [settingsOpen, setSettingsOpen] = useState(false)
  // 设置浮层落在哪一页：'general' = 从设置图标进来；'models' = Z5「模型配置」进来；
  // undefined = 没有指定（关掉时归位，让 SettingsDialog 保留用户上次停的页签）。
  const [settingsTab, setSettingsTab] = useState(undefined)
  // 回收站浮层（命令面板；后端未实现）
  const [trashOpen, setTrashOpen] = useState(false)

  return {
    theme, setTheme, page, setPage, proto, setProto,
    railOpen, setRailOpen, railNarrow, setRailNarrow,
    ...aux,
    compact, setCompact, traceCollapsed, setTraceCollapsed,
    logFilter, setLogFilter, activeRound, setActiveRound, procOpen, setProcOpen,
    runtimeOpen, setRuntimeOpen,
    cmdOpen, setCmdOpen, settingsOpen, setSettingsOpen,
    settingsTab, setSettingsTab, trashOpen, setTrashOpen,
  }
}

// 辅助区（Z3R）状态：显隐 + 宽 + 已打开的页签集合 + 当前激活页签。
// 🔴 2026-11-01：页签条**默认只显示**「任务步骤」，其余四个从 Z7 图标轨道点开。
function useAuxState() {
  // 当前工具页签（'browser' | 'steps' | 'feed' | 'alert' | 'download'）；默认 = AUX_DEFAULT_TOOL。
  const [auxTool, setAuxTool] = useState(AUX_DEFAULT_TOOL)
  // 已打开的页签集合（页签条只画这些）：默认只有「任务步骤」。
  const [auxTabs, setAuxTabs] = useState(AUX_DEFAULT_OPEN)
  // 默认宽；AuxPane 拖动改 px + 双击复位
  const [auxWidth, setAuxWidth] = useState(560)
  // 辅助区显示/隐藏开关（默认开；可在 AppBar 右列图标按钮 / 命令面板 / 快捷键切换）。
  //   实现语义：关掉时 AuxPane 不挂载 —— 而不是 display:none（display:none 仍会按比例占宽）。
  const [auxOpen, setAuxOpen] = useState(true)
  // 内置浏览器的**网址** tab（与上面那套辅助页签不是一回事）：一个网址 = 一个原生 browser。
  //   放壳体级 ⇒ 切走 aux 页签再回来，网址与历史都还在（组件卸载不丢）。
  const [webTabs, setWebTabs] = useState([])
  const [webActive, setWebActive] = useState(0)
  // 「用内置浏览器打开某网址」的请求（markdown 链接用）：web 页签没开时先切过去再开。
  //   nonce 递增 ⇒ 同一个网址连点两次也会被重新处理。
  const [webReq, setWebReq] = useState(null)
  // aux「文件查看」的**子 tab**（一个文件一个 tab）+ 激活项；放壳体级 ⇒ 切走 aux 页签再回来还在。
  const [fileTabs, setFileTabs] = useState([])
  const [fileActive, setFileActive] = useState(0)

  return {
    auxTool, setAuxTool, auxTabs, setAuxTabs, auxWidth, setAuxWidth, auxOpen, setAuxOpen,
    webTabs, setWebTabs, webActive, setWebActive, webReq, setWebReq,
    fileTabs, setFileTabs, fileActive, setFileActive,
  }
}

// 会话 store（sessionReducer + 最新值 ref）。
function useSessionStore() {
  const [state, dispatch] = useReducer(sessionReducer, initialSessionState)
  // 用 ref 跟踪最新 state —— sendMessage 是 async，闭包里的 state 会 stale
  const stateRef = useRef(state)
  stateRef.current = state

  return {
    state, dispatch, stateRef,
  }
}

// 当前打开的会话与其项目信息（focus）。
function useFocusState() {
  // 所有会话统一视为"编程"模式（用户原话"默认所有对话都是编程"）。
  const [interruptDismissed, setInterruptDismissed] = useState(false)
  // Rail 打开的会话带上的项目信息（Z1 的 project 徽标 / Z5 的权限 chip / Z6 的路径都读它）
  const [focus, setFocus] = useState({ session: null, projectId: null, projectName: '', projectPath: '' })
  // sendMessage 是 async，闭包里的 focus 会 stale ⇒ 一律走 ref 取「此刻该会话该用的项目」
  // （与 modelBySessionRef / stateRef 同一套写法）。chat_start 的 project_id 由它提供。
  const focusRef = useRef(focus)
  focusRef.current = focus

  return {
    interruptDismissed, setInterruptDismissed,
    focus, setFocus, focusRef,
  }
}

// Composer 草稿槽（每会话一份：text / attachments / images）。
function useDraftSlots(stateRef, focusRef) {
  // ---- Z5 Composer 草稿（每会话一份：text / attachments / images）----
  // 真源两个层次：
  //   · 渲染 = 本 state（切会话立刻有内容，不等 IPC）；
  //   · 持久 = conversationlist.config.$.composer（lib/drafts.js 负责防抖落库 / flush / 读回）。
  // 🔴 必须按 sid 分槽：切会话时 Composer 不卸载，单值 draft 会把 A 会话没发出去的内容带到 B。
  const [drafts, setDrafts] = useState({})
  const draftsRef = useRef(drafts)
  draftsRef.current = drafts
  // 本会话的「草稿归属项目」——落库要 (project_id, conversation_id) 才能定位到库行。
  // 取打开该会话时的 focus（会话的 project_id 不会变，换项目 = 换会话）。
  // sid -> projectId
  const draftProjectRef = useRef(new Map())
  function draftOf(sid) { return (sid && draftsRef.current[sid]) || emptyDraft() }
  // 草稿落库的 pid：优先「打开该会话时登记的项目」；没登记过（如 handleNewChat 新建的会话）
  // 且正是当前会话 ⇒ 用 focus 里的项目（同一项目下新建，cwd 反推的也是它）。
  function projectOfDraft(sid) {
    const known = draftProjectRef.current.get(sid)
    if (known != null) return known
    if (sid && sid === stateRef.current.activeSessionId) return focusRef.current.projectId ?? 0
    return 0
  }

  // 「新建任务」草稿：未绑定项目的会话（伪 sid DRAFT_SID）。draftTask=false = 无草稿；
  // pendingProjectId = Composer 下拉当前选中的项目（0 = 未指定项目）。发送时才落库。
  const [draftTask, setDraftTask] = useState(false)
  const [pendingProjectId, setPendingProjectId] = useState(0)
  // 草稿落库成功后 +1 —— Rail 监听该 tick 重拉 list_projects。
  // 为什么需要：Rail 持**独立** project store（非 homeStore），materializeDraft 的 session/add
  // 只进 homeStore，Rail 看不到 → 左栏不出现新会话行（用户报障：发送后会话列表不更新）。
  const [railRefreshTick, setRailRefreshTick] = useState(0)

  return {
    draftsRef, draftProjectRef, draftOf, projectOfDraft,
    setDrafts, draftTask, setDraftTask,
    pendingProjectId, setPendingProjectId,
    railRefreshTick, setRailRefreshTick,
  }
}

// Z5 模型下拉（可选项来源 + 每会话选中值）。
function useModelOptions() {
  // ---- Z5 模型下拉 ----
  // 可选项 = 模型库里在用的模型（命令 model_list_all；不按分类过滤，见 providerApi）。
  const [chatModels, setChatModels] = useState([])
  // 每个会话选中的模型标识（sid -> model_id）。表里没有的会话用「库默认」。
  const [modelBySession, setModelBySession] = useState({})
  const modelBySessionRef = useRef(modelBySession)
  modelBySessionRef.current = modelBySession
  const chatModelsRef = useRef(chatModels)
  chatModelsRef.current = chatModels

  // Z5 模型下拉的选项来源。失败/无桥（浏览器预览）时保持空列表 —— 下拉此时退回只读 chip，
  // 不编一份假模型列表冒充「可选项」（与 lib/projects 的 mock 口径一致：预览不写库、不造假数据）。
  const reloadChatModels = useCallback(async () => {
    try {
      const res = await providerApi.listAllModels()
      if (res && res.ok === false) return
      setChatModels(chatModelsOf(res))
    } catch (_) { /* 桥不可用 / 超时：保持现状 */ }
  }, [])
  useEffect(() => { reloadChatModels() }, [reloadChatModels])

  // 设置页改了模型库（新增/删除模型、改「全局默认模型」）⇒ 广播 ⇒ 这里重拉。
  // 🔴 必须监听：本组件的 chatModels 与设置页是两个独立 state，
  //    不重拉则「设为全局默认」后下拉的当前值会继续停在旧默认（零报错）。
  useEffect(() => {
    const sync = () => { reloadChatModels() }
    window.addEventListener(MODELS_CHANGED_EVENT, sync)
    return () => window.removeEventListener(MODELS_CHANGED_EVENT, sync)
  }, [reloadChatModels])

  // sendMessage 是 async，闭包里的 state 会 stale ⇒ 一律走 ref 取「此刻该会话该用的模型」。
  // 返回 undefined = 不下发 model 字段（后端回落**模型库里的全局默认模型** = is_default=1 那行）。
  // 🔴 返回的是**模型行主键 mid**（整数）—— 不是模型名字符串。
  function currentModelId(sid) {
    const sel = modelBySessionRef.current[sid]
    if (sel !== undefined) return sel
    const def = defaultChatModel(chatModelsRef.current)
    return def ? def.mid : undefined
  }

  return {
    chatModels, modelBySession, setModelBySession,
    reloadChatModels, currentModelId,
  }
}

// HomeView（冷启动）的数据源。
function useHomeStore() {
  // ---- HomeView（冷启动）的数据源 ----
  // 设计稿 §5.3：没有项目时进 Home，有项目时进 chat。App 自己拿一份**只读**的项目快照
  // （list_projects；与 Rail 各一份 —— Rail 那份用于项目树/增删改，这份只用于「冷启动判定 +
  //  最近项目卡片 + 命令条落点」。两份都是同一命令的只读结果，冷启动各拉一次，代价可接受）。
  const [homeStore, homeDispatch] = useReducer(projectReducer, initialProjectState)
  const [homeReady, setHomeReady] = useState(false)
  // showHome：null = 未定；true = 冷启动无项目，停在 Home；false = 进正常两页。
  const [showHome, setShowHome] = useState(null)
  // 是否已建过默认会话（冷启动只建一次，且只在「有项目、进 chat」时建）
  const bootRef = useRef(false)
  // Home 命令条：先建会话、等 activeSessionId 就位后再发这条文本
  const pendingHomeSendRef = useRef('')

  return {
    homeStore, homeDispatch, homeReady, setHomeReady,
    showHome, setShowHome, bootRef, pendingHomeSendRef,
  }
}

// 流式落字缓冲、停止标记与 F2 兜底轮询 timer。
function useStreamBuffers(dispatch) {
  // 停止请求标记：sid -> {requested}（取消后等 done{reason:'cancelled'} 才收口）
  const stopRequestsRef = useRef(new Map())
  // 每 session 的流式落字状态：sid -> { messageId, buf, rafId, acc }
  // acc = 已分发进 reducer 的累计文本（closeStream 据此与 done 内容比对）
  const streamRef = useRef(new Map())
  // F2 兜底轮询：sid -> { idleCount, eventSeen } —— 当 window.onCppEvent 主通道卡死时，
  // 用 chat_status 主动探测；连续 5 次 idle 且期间没收到事件 → 判定通道挂死，给 UI 弹提示。
  const pollStateRef = useRef(new Map())
  // poll timer id（setInterval 返回值）：所有收口路径（closeStream / handleStop /
  // handleDestroySession / onChatEvent done / 卸载 useEffect cleanup）都必须 clearInterval。
  // StrictMode 双 mount 会让 effect mount→unmount→mount 来一遍，不 cleanup 会泄漏两个 timer。
  // Per-sid poll timers. A single shared ref made sendMessage in session B clear session
  // As timer, permanently disabling As idle fallback while A still showed typing.
  // Keeping one timer per sid makes every clearInterval below exact.
  const pollTimerRef = useRef(new Map())
  // Clear one sids F2 timer; no-op and idempotent when absent.
  function clearPollTimer(sid) {
    const t = pollTimerRef.current.get(sid)
    if (t !== undefined) { clearInterval(t); pollTimerRef.current.delete(sid) }
  }
  // 流式合帧 / 收口 / 取累计：实现在 lib/streamBuffer.js（纯函数，显式收 streams 与回调，
  // 便于独立测试）。这里只做三行薄封装，把 streamRef.current 与 dispatch / clearPollTimer
  // 绑进来，使 sendMessage / handleStop 里的调用点一字不改。
  //
  // 🔴 round 必须透传（用户 2026-10-21 报障：对话内容乱掉、工具卡全堆在最下面）：
  //   合帧缓冲按轮分组（轮号一变立刻把上一轮的增量发出去），轮号来自 uipc content 事件的 r。
  //   这里漏传 ⇒ 缓冲里的轮号恒为 0 ⇒ 正文全灌进**最后一块**（各轮正文互相覆盖、只剩末轮），
  //   工具卡的归属也乱了。调用方（useAppChat）按 ev.r 传第三参，这里必须接住并交给 streamBuffer。
  const queueDelta = (sid, delta, round) =>
    queueDeltaImpl(streamRef.current, sid, delta, dispatch, round)
  const closeStream = (sid, finalContent) =>
    closeStreamImpl(streamRef.current, sid, finalContent, dispatch, clearPollTimer)
  const streamAcc = (sid) => streamAccImpl(streamRef.current, sid)

  return {
    stopRequestsRef, streamRef, pollStateRef, pollTimerRef,
    clearPollTimer, queueDelta, closeStream, streamAcc,
  }
}

