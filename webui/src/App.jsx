// zone/ 目录按界面树组织（shell / rail / col / pages / aside / overlays / shared）——
// 目录名与 Shell.jsx 里的布局树一一对应。
import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import Shell from './components/zone/shell/Shell'
import Rail from './components/zone/rail/Rail'
import { Icon } from './components/zone/shared/icons'
import ProcessView from './components/ProcessView'
import CommandPalette from './components/zone/overlays/CommandPalette'
import SettingsModal from './components/zone/overlays/SettingsModal'
import TrashView from './components/zone/rail/TrashView'
import RuntimeManager from './components/runtime/RuntimeManager'
import HomePage from './components/zone/pages/HomePage'
import { readTextFile, revealProject, pickFiles, projectsOfWorkspace, setSessionModel } from './lib/projects'
import { modelCounts, logRows, logTreeOf } from './lib/runmodel'
import { subAgentsOfCurrentTurn } from './lib/subAgents'
import { buildPaletteCommands } from './lib/paletteCommands'
import { showToast } from './lib/toast'
import { dlActiveCount, dlList } from './lib/download'
import { AUX_DEFAULT_TOOL, AUX_DEFAULT_OPEN, closeAuxTab, toggleAuxTab } from './lib/auxTools'
import { DRAFT_SID } from './app/appConsts'
import { useAppState } from './app/useAppState'
import { useDocLinks } from './app/useDocLinks'
import { MdLinkCtx } from './components/zone/shared/MdLinkCtx'
import { useAppDrafts } from './app/useAppDrafts'
import { useAppQueue } from './app/useAppQueue'
import { useAppChat } from './app/useAppChat'
import { useAppRuntime } from './app/useAppRuntime'
import { useAppActions } from './app/useAppActions'

// 状态装配：各 hook 的接线 + 合并后的字段包（App 只负责界面拼装）。
function useAppBundle() {
  const appState = useAppState({})
  const appDrafts = useAppDrafts({ ...appState })
  // 会话级用户消息队列（待发项）：队列行 + 正在编辑的那一项（App 持有，Composer 经 props 接收）。
  const appQueue = useAppQueue({ ...appState })
  // 日志页库内数据刷新的中转句柄：useAppChat 先于 useAppActions 创建 ⇒ 不能直接引用后者的函数。
  // （与 useAppState 里 focusRef.current = focus 同一套写法。）
  const refreshLogsRef = useRef(() => {})
  // 冷启动恢复刷新前那条会话的中转句柄：useAppRuntime 先于 useAppActions 创建 ⇒ 同上。
  const openSessionRef = useRef(() => {})
  // 会话对账的中转句柄：useAppChat 先于 useAppActions 创建 ⇒ 同上。
  // 🔴 队列调度归后端 ⇒ 后端自动续跑起的那一轮，靠这条对账接进前端。
  const reconcileRef = useRef(() => {})
  const appChat = useAppChat({
    ...appState, ...appDrafts, ...appQueue,
    onRunFinished: (sid) => refreshLogsRef.current(sid),
    // 编辑队列项已生效 ⇒ 退出编辑态（下一条消息重新入队，不再覆盖那一条）。
    onQueueEditApplied: () => appQueue.cancelEdit(),
    reconcileSession: (sid) => reconcileRef.current(sid),
  })
  const appRuntime = useAppRuntime({ ...appState, ...appDrafts, ...appChat, openSessionRef })
  const appActions = useAppActions({ ...appState, ...appDrafts, ...appChat, ...appRuntime })
  refreshLogsRef.current = (sid) => appActions.refreshSessionLogs(sid)
  openSessionRef.current = (row) => appActions.onOpenSession(row)
  reconcileRef.current = (sid) => appActions.reconcileSessionBySid(sid)

  return {
    ...appState, ...appDrafts, ...appQueue, ...appChat, ...appRuntime, ...appActions,
    appQueue, appChat, appActions,
  }
}

// 全局下载数据源：下载页**开着**时由面板自己 1s 轮询（DownloadPanel 内的定时器）；
// 页签徽标要一直准 ⇒ 面板没开时 App 这侧补一个 3s 慢轮询。两边互斥，任何时刻只有一个定时器。
function useDownloadFeed(app) {
  const panelLive = app.auxTool === 'download' && app.auxOpen && !app.compact
  const [items, setItems] = useState([])
  const onItems = useCallback((list) => setItems(list || []), [])
  useEffect(() => {
    if (panelLive) return undefined
    let alive = true
    const t = setInterval(() => {
      dlList().then((list) => { if (alive) setItems(list || []) }).catch(() => {})
    }, 3000)
    return () => { alive = false; clearInterval(t) }
  }, [panelLive])
  return { items, onItems, active: dlActiveCount(items) }
}

// ★ 对话区当前显示**哪个 Agent** 的对话记录：'main' = 主 Agent，数字 = 某个子 Agent 的 subid。
//   右上角「Agent 工具栏」的方框点谁就切谁（用户 2026-10-31 要求）。
// 🔴 切会话 ⇒ 回到主 Agent（子 Agent 属于上一会话）。🔴 选中的子 Agent 从列表消失 ⇒ 回到主 Agent。
function useSelAgent(activeSessionId, subAgents) {
  const [selAgent, setSelAgent] = useState('main')
  useEffect(() => { setSelAgent('main') }, [activeSessionId])
  const ids = Object.keys(subAgents || {}).join(',')
  useEffect(() => {
    if (selAgent === 'main') return
    if (!ids.split(',').includes(selAgent)) setSelAgent('main')
  }, [ids, selAgent])
  return { selAgent, setSelAgent }
}

// 切会话 ⇒ 拉待发队列 + 请后端看一眼队列（起哪条由后端决定）+ 对账接管；漏了 ⇒ 队列里那条没人跑。
// 🔴 形参收整个 `state`（不拆成 activeSessionId）⇒ 函数体内的调用语句与抽取前**逐字相同**
//    （selftest-queuesend.mjs 按源码字面量断言 `app.appChat.onRoundIdle(state.activeSessionId)`）。
function useSessionQueueSync(app, state) {
  const { appQueue } = app
  useEffect(() => {
    appQueue.cancelEdit()
    if (!state.activeSessionId) return
    appQueue.refreshQueue(state.activeSessionId, { silent: true })
    app.appChat.onRoundIdle(state.activeSessionId)
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [state.activeSessionId])
}

// ★ 右上角「Agent 工具栏」的子 Agent 方框 = **当前最新一轮（当前 msg_id）** 的那些；
//   已结束的旧轮不再显示（用户 2026-10-31 要求）。工具卡里的子 Agent 对话仍用完整字典。
function useTurnSubAgents(model, messages) {
  return useMemo(
    () => subAgentsOfCurrentTurn(model.subAgents, messages, model.feed),
    [model.subAgents, model.feed, messages]
  )
}

export default function App() {
  const app = useAppBundle()
  const { state, model, appQueue, appActions, setPage, patchDraft, pendingEdit } = app
  const download = useDownloadFeed(app)

  useSessionQueueSync(app, state)

  // 正在编辑的队列项（只认当前会话的；别的会话的编辑态自动作废）。
  const queueEditId = pendingEdit && pendingEdit.sid === state.activeSessionId ? pendingEdit.id : 0

  // 「编辑」：把该条文本回填到输入框（用户改完发送 ⇒ 覆盖原项，而不是新增一条）。
  const onQueueEdit = (item) => {
    appQueue.beginEdit(item)
    patchDraft(state.activeSessionId, { text: item.message || '' })
  }

  // 切到「日志」页 ⇒ 重新拉一次库内数据（层级树 + 平铺行）。
  // 为什么：树是**库里的快照** ⇒ 刚跑完的那一轮在落库前拉不到 ⇒ 进页面必须重拉一次。
  const openLogPage = () => {
    setPage('log')
    appActions.refreshSessionLogs(state.activeSessionId)
  }

  // 页签角标 / 轨道角标都取同一份统计（runmodel 的派生量）；命令面板命令表见 lib/paletteCommands.js。
  const counts = modelCounts(model)
  const paletteCommands = paletteCommandsOf(app)

  const turnSubAgents = useTurnSubAgents(model, app.activeSession?.messages)

  // ★ 对话区当前显示**哪个 Agent** 的对话记录（'main' = 主 Agent，数字 = 某个子 Agent 的 subid）。
  const { selAgent, setSelAgent } = useSelAgent(state.activeSessionId, turnSubAgents)

  return (
    <AppShell
      app={app}
      queueEditId={queueEditId}
      onQueueEdit={onQueueEdit}
      openLogPage={openLogPage}
      paletteCommands={paletteCommands}
      counts={counts}
      download={download}
      selAgent={selAgent}
      onSelectAgent={setSelAgent}
      turnSubAgents={turnSubAgents}
    />
  )
}

// markdown 链接的动作上下文（壳体层注入）：三个打开动作 + 项目根（相对链接的兜底基准）。
function DocLinkProvider({ app, children }) {
  const actions = useDocLinks(app)
  const value = useMemo(
    () => ({ actions, projectRoot: app.focus.projectPath || '' }),
    [actions, app.focus.projectPath],
  )
  return <MdLinkCtx.Provider value={value}>{children}</MdLinkCtx.Provider>
}

// 壳体布局：<Shell> 的各区域参数交给下面的 builder 生成（JSX 结构与原来一致）。
function AppShell(props) {
  const { app, queueEditId, onQueueEdit, openLogPage, paletteCommands, counts, download,
    selAgent, onSelectAgent, turnSubAgents } = props
  return (
    <DocLinkProvider app={app}>
      <Shell
      theme={app.theme}
      layout={app.compact ? 'compact' : 'studio'}
      home={homeNodeOf(app)}
      app={appBarProps(app)}
      rail={railNodeOf(app)}
      aux={auxProps(app, download)}
      status={statusProps(app)}
      tabs={tabsProps(app, counts, openLogPage, selAgent, onSelectAgent, turnSubAgents)}
      conv={convProps(app, selAgent)}
      feed={app.model.feed}
      alerts={app.model.alerts}
      trace={traceProps(app)}
      composer={{
        ...composerMainProps(app, queueEditId),
        ...composerModelProps(app),
        ...composerProjectProps(app),
        ...composerQueueProps(app, queueEditId, onQueueEdit),
      }}
      hint={hintProps(app, counts)}
      track={trackProps(app, counts)}
      logs={logsProps(app)}
    >
        {procTreeOf(app)}
        <CommandPalette
          open={app.cmdOpen}
          commands={paletteCommands}
          onClose={() => app.setCmdOpen(false)}
        />
        <SettingsModal
          open={app.settingsOpen}
          tab={app.settingsTab}
          theme={app.theme}
          onThemeChange={app.setTheme}
          // 关设置页时重拉一次模型库：用户可能刚在里面加了 / 删了模型，
          // 不重拉则 Z5 下拉仍停在旧列表（「改了设置但下拉没变」= 界面说谎）。
          // tab 归 undefined：下次从普通设置图标进来不强行定位（见 SettingsDialog 的同步 effect）。
          onClose={() => { app.setSettingsOpen(false); app.setSettingsTab(undefined); app.reloadChatModels() }}
        />
        <TrashView open={app.trashOpen} onClose={() => app.setTrashOpen(false)} />
        {runtimeNodeOf(app)}
      </Shell>
    </DocLinkProvider>
  )
}

// 进程树浮层（Z7 工具链入口）。
function procTreeOf(app) {
  const { procOpen, setProcOpen } = app
  return procOpen ? (
    <div className="z-overlay" onClick={() => setProcOpen(false)} role="presentation">
      <div className="z-modal" onClick={(e) => e.stopPropagation()} role="dialog" aria-label="进程树">
        <div className="z-modal-h">
          <div className="z-modal-ht">
            <div className="z-modal-title">工具链 / 进程树</div>
            <div className="z-modal-sub">数据来源：bridge 的 get_proc_tree（真实子进程树）</div>
          </div>
          <button className="z-mini" title="关闭" aria-label="关闭" onClick={() => setProcOpen(false)}>
            <Icon name="close" size={14} />
          </button>
        </div>
        <div className="z-modal-body"><ProcessView /></div>
      </div>
    </div>
  ) : null
}

// 语言与版本浮层（Z7「语言与版本」入口）。
function runtimeNodeOf(app) {
  const { runtimeOpen, setRuntimeOpen, focus } = app
  return (
    <RuntimeManager
      open={runtimeOpen}
      onClose={() => setRuntimeOpen(false)}
      projectPath={focus.projectPath}
    />
  )
}

// HomeView 节点（§5.3）：冷启动无项目时替换两页那一摞。
//   showHome === null（判定中）也先给 Home 的加载态 —— 避免先闪一下「空对话」再切走。
function homeNodeOf(app) {
  const { showHome, homeRecents, homeStore, homeRetry, onHomeOpenProject, homeNewSession, homeCommand, homeAddProject } = app
  return showHome !== false ? (
    <HomePage
      projects={homeRecents}
      loading={showHome === null || homeStore.loading}
      error={homeStore.error}
      onRetry={homeRetry}
      onOpenProject={onHomeOpenProject}
      onNewSession={homeNewSession}
      onCommand={homeCommand}
      onAddProject={homeAddProject}
    />
  ) : null
}

// 命令面板命令表 —— 表体与「有意不列哪几条」的理由见 lib/paletteCommands.js
function paletteCommandsOf(app) {
  const { setPage, handleNewChat, theme, setTheme, railOpen, setRailOpen, setProcOpen, setSettingsOpen, setTrashOpen } = app
  return buildPaletteCommands({
    setPage, handleNewChat, theme, setTheme, railOpen, setRailOpen, setProcOpen, setSettingsOpen, setTrashOpen,
  })
}

// 顶栏（AppBar）区域参数。
function appBarProps(app) {
  const { focus, railOpen, setRailOpen, setTheme, auxOpen, setAuxOpen, setCmdOpen, setSettingsTab, setSettingsOpen } = app
  const { auxTabs, setAuxTabs, auxTool, setAuxTool } = app
  return {
    appName: 'memoc',
    workspace: focus.projectName ? { name: focus.projectName } : null,
    railOpen,
    onToggleRail: () => setRailOpen((v) => !v),
    onToggleTheme: () => setTheme((t) => (t === 'dark' ? 'light' : 'dark')),
    // 辅助区开关按钮在 AppBar 右列（「切换配色」右侧）。
    auxOpen,
    // 🔴 2026-11-01：打开时若一个页签都没开 ⇒ 补上默认页签（否则辅助区是条空页签栏）。
    onToggleAux: () => {
      if (auxOpen) { setAuxOpen(false); return }
      if (!auxTabs.length) { setAuxTabs(AUX_DEFAULT_OPEN); setAuxTool(AUX_DEFAULT_TOOL) }
      setAuxOpen(true)
    },
    // mac 三点 / 窗体三按钮 在 AppBar 内部自绘（直接发 IPC 给 C++ sink）。
    // 系统标题栏依然自带 min/max/close（WS_OVERLAPPEDWINDOW）—— AppBar 自绘是额外的。
    showMacDots: false,
    showWindowControls: false,
    // 命令面板 / 设置：真实回调（按钮不再 disabled，点了即开浮层）
    onCommandPalette: () => setCmdOpen(true),
    // 从设置图标进 ⇒ 明确落在通用页（不给「上次停在模型页」的意外）。
    onSettings: () => { setSettingsTab('general'); setSettingsOpen(true) },
}
}

// 左栏（Rail）节点：收起时不渲染（display:none 由 React 控制）。
function railNodeOf(app) {
  const { railOpen, railNarrow, setRailOpen, state, onOpenSession, onNewSession, onNewTask, onWorkspaceChanged, railRefreshTick, setSettingsTab, setSettingsOpen } = app
  return (railOpen && !railNarrow) ? (
    <Rail
      // Rail 不接 collapsed；左栏收起 = 不传该节点，display:none 由 React 控制。
      // <600px 自动收由 railNarrow 判（600–899 显示 Rail）。
      onToggleCollapsed={() => setRailOpen((v) => !v)}
      // app 对象不下发 onToggleAux —— 辅助区开关按钮在 AppBar 右列内部自绘。
      activeSessionId={state.activeSessionId}
      onOpenSession={onOpenSession}
      onNewSession={onNewSession}
      onNewTask={onNewTask}
      // Rail 切工作区时通知 App 重拉 homeStore —— Composer 项目下拉的选项
      // 按**当前选中**工作区过滤（homeStore.activeWorkspaceId 由后端 list_projects 回真值）。
      onWorkspaceChanged={onWorkspaceChanged}
      // 草稿落库成功后 tick+1 → Rail 重拉列表（左栏立即出现新会话行）。
      refreshTick={railRefreshTick}
      onSettings={() => { setSettingsTab('general'); setSettingsOpen(true) }}
    />
  ) : null
}

// markdown 链接要用的两块状态：内置浏览器的打开请求 + 「文件查看」的子 tab。
function auxDocState(app) {
  const { webReq, setWebReq, fileTabs, setFileTabs, fileActive, setFileActive } = app
  return { webReq, setWebReq, fileTabs, setFileTabs, fileActive, setFileActive }
}

// 辅助区（AuxPane + ProjectBrowser + ToolFeed/AlertLog）参数。
function auxProps(app, download) {
  const { auxTool, setAuxTool, auxWidth, setAuxWidth, auxOpen, setAuxOpen, compact, model, focus, auxTabs, setAuxTabs } = app
  const { webTabs, setWebTabs, webActive, setWebActive } = app
  return {
    // D49：辅助区（AuxPane + ProjectBrowser + 现有 ToolFeed/AlertLog）
    tool: auxTool,
    // 🔴 2026-11-01：页签条只画**已打开**的页签（默认只有「任务步骤」），每颗带关闭按钮。
    tabs: auxTabs,
    onToolChange: setAuxTool,
    // 关页签：关掉激活页签 ⇒ 激活相邻页签；关到空 ⇒ 整个辅助区收起（Z7 图标可再点开）。
    onTabClose: (t) => {
      const next = closeAuxTab(auxTabs, auxTool, t)
      setAuxTabs(next.tabs)
      setAuxTool(next.active)
      if (!next.active) setAuxOpen(false)
    },
    width: auxWidth,
    onWidthChange: setAuxWidth,
    // 内置浏览器的网址 tab（壳体级 ⇒ 切走 aux 页签再回来，网址还在）。
    webTabs, setWebTabs, webActive, setWebActive,
    // markdown 链接用的两块状态（内置浏览器打开请求 / 文件查看的子 tab）。
    ...auxDocState(app),
    // D51：Z-Aux 显隐；D65③：<900（compact）自动收
    open: auxOpen && !compact,
    onOpenChange: setAuxOpen,
    // 工具②/③数据原状沿用
    feed: model.feed,
    alerts: model.alerts,
    logDir: model.logDir,
    // 逐行 diff（按「轮次+步号」索引）—— 工具调用页签的 ToolCard 展开时画逐行增删。
    diffs: model.stepDiffs,
    // 工具②任务步骤（v1.15.1 需求 1）：原会话区的「任务步骤卡」搬到此处。
    // 唯一数据源 = messagelist.tasksteps（runmodel.tasksteps）：
    //   实时 = 后端 tasksteps 事件；历史 = load_session_tasksteps 读库。
    tasksteps: model.tasksteps,
    agentName: focus.session?.agent_name || null,
    // 工具①项目浏览依赖项目根：focus.session.project_id + focus.projectPath
    projectId: focus.projectId,
    projectPath: focus.projectPath,
    // 资源管理器入口（与 reveal_project 同源）
    onRevealProject: () => focus.projectId && revealProject({ projectId: focus.projectId })
      .catch((e) => showToast(`打开失败：${e?.message || e}`)),
    // 下载页（DownloadPanel）：记录列表 + 页签徽标的活动任务数 + 列表回写句柄。
    downloadItems: download.items,
    downloadActive: download.active,
    onDownloadItems: download.onItems,
  }
}

// 状态区（StatusBar）参数。
function statusProps(app) {
  const { activeSession, model, elapsed, handleStop, state, focus } = app
  return {
    session: activeSession,
    model,
    elapsed,
    busy: !!activeSession?.typing,
    // agent_name 就在 Rail 传来的会话行里（list_projects 的 sessionsByProject 每行都带，
    // 由库 conversationlist.config 的 agent_name 直出）。
    agentName: focus.session?.agent_name || null,
    // onStop：StatusBar 顶栏**不再**放「中断本轮」按钮（用户 2026-10-22 要求去掉），
    // 但 Esc 快捷键仍走这条（Shell 的 useKeys）⇒ 这里不能删。
    onStop: () => handleStop(state.activeSessionId),
}
}

// 页签（tabs）参数。
function tabsProps(app, counts, openLogPage, selAgent, onSelectAgent, turnSubAgents) {
  const { page, setPage, compact, model } = app
  return {
    page,
    onPage: (p) => (p === 'log' ? openLogPage() : setPage(p)),
    counts,
    compact,
    // ★ Agent 工具栏的数据源：**当前最新一轮**的子 Agent 字典（已结束的旧轮已过滤掉）。
    subAgents: turnSubAgents || model.subAgents || {},
    selAgent,
    onSelectAgent,
}
}

// 对话区（Conv）参数。
function convProps(app, selAgent) {
  const { activeSession, model, focus, interruptDismissed, setInterruptDismissed, continueRun, loadingOlderSids, histLoadingSids, state, loadOlderMessages, dispatch } = app
  const sid = state.activeSessionId
  return {
    messages: activeSession?.messages || [],
    feed: model.feed,
    // 逐行 diff（按「轮次+步号」索引）—— 工具卡展开时画逐行增删。
    diffs: model.stepDiffs,
    busy: !!activeSession?.typing,
    agentName: focus.session?.agent_name || null,
    round: model.round,
    interrupted: model.finished && model.cancelled && !interruptDismissed,
    onContinue: continueRun,
    onDrop: () => setInterruptDismissed(true),
    // 顶部翻页（v1.15.8）：hasMore = 库里还有没有更早消息；loadingOlder = 在途标记；
    // onLoadOlder = 滚到顶时的取数回调（游标/防并发在 App 侧统一管）。
    hasMore: !!activeSession?.histHasMore,
    loadingOlder: loadingOlderSids.has(sid),
    onLoadOlder: () => loadOlderMessages(sid),
    // 慢路径拉历史在途（历史走后端后台线程 ⇒ 界面不卡但要给出反馈）。
    loadingHistory: histLoadingSids.has(sid),
    // 内部机制（上下文压缩）进行中 ⇒ 对话区居中显示「正在压缩上下文..」。
    compressing: !!model.compressing,
    compressLabel: model.compressLabel || '',
    // 子 Agent 的实时流（调度工具卡里画子 Agent 的对话）+「展开全部」开关。
    subAgents: model.subAgents || {},
    // ★ 当前显示哪个 Agent 的对话记录（'main' 或某个 subid）；由右上角工具栏切换。
    selAgent: selAgent || 'main',
    expandAll: !!model.expandAll,
    onExpandAll: (v) => dispatch({ type: 'expandAll', sid, value: v }),
  }
}

// 思维链（trace）参数。
function traceProps(app) {
  const { model, traceCollapsed, setTraceCollapsed } = app
  return { round: model.round, trace: model.trace, collapsed: traceCollapsed, onToggle: () => setTraceCollapsed((v) => !v) }
}

// Composer 参数（正文 / 附件 / 图片 / 发送）。
function composerMainProps(app, queueEditId) {
  const { draftOf, state, patchDraft, handleComposerSend, handleStop, handleNewChat, activeSession, focus, model } = app
  return {
    // 草稿按会话分槽（drafts[sid]）：切会话各自保留文本 / 附件 / 图片，且都落库
    // （conversationlist.config.$.composer）。未发送的内容不再跨会话串台。
    value: draftOf(state.activeSessionId).text,
    onChange: (v) => patchDraft(state.activeSessionId, { text: v }),
    attachments: draftOf(state.activeSessionId).attachments,
    onAttachmentsChange: (list) => patchDraft(state.activeSessionId, { attachments: list }),
    images: draftOf(state.activeSessionId).images,
    onImagesChange: (list) => patchDraft(state.activeSessionId, { images: list }),
    // 粘贴板 tab（图片已上传成文件 / 文本原文）：与附件一样按会话持有。
    pastes: draftOf(state.activeSessionId).pastes,
    onPastesChange: (list) => patchDraft(state.activeSessionId, { pastes: list }),
    // 原生文件多选（pick_files）：附件拿到真路径才能进草稿并被重新读出。
    onPickFiles: () => pickFiles({ title: '选择附件' }),
    // 草稿会话在此拦截发送 —— 先落库换真 cid 再走 sendMessage（失败保留输入）。
    // 🔴 queueEditId > 0 ⇒ 这条是「编辑队列项」：发送时覆盖原项（不是新增一条）。
    onSend: (v, imgs) => handleComposerSend(v, imgs, queueEditId),
    onStop: () => handleStop(state.activeSessionId),
    onNewChat: handleNewChat,
    busy: !!activeSession?.typing,
    // 「正在中断…」：用户点了取消、等后端把当前步骤收尾（后端取消是协作式的）。
    stopping: !!activeSession?.stopping,
    projectName: focus.projectName,
    model: model.model,
  }
}

// Composer 参数（模型下拉）。
function composerModelProps(app) {
  const { modelOptions, activeModelId, setModelBySession, state, projectOfDraft } = app
  return {
    // 模型下拉：选项来自模型库；选中值按会话记，并落库到 config.$.model_id
    //（切会话 / 重开程序都恢复上次选的那个；写库失败只留痕，不挡发消息）。
    // 🔴 id = 模型**行主键 mid**（整数），不是模型名字符串。
    models: modelOptions,
    modelId: activeModelId,
    onModelChange: (id) => {
      const sid = state.activeSessionId
      setModelBySession((prev) => ({ ...prev, [sid]: id }))
      // 草稿会话无库行，等物化后再写
      if (!sid || sid === DRAFT_SID) return
      setSessionModel({ projectId: projectOfDraft(sid), conversationId: sid, modelId: id })
        .catch((e) => console.warn('[app] 保存会话模型失败:', e?.message || e))
    },
    disabled: false,
}
}

// Composer 参数（项目下拉 / @ 引用文件）。
function composerProjectProps(app) {
  const { draftTask, state, homeStore, pendingProjectId, setPendingProjectId, composerAddProject, focus, setSettingsTab, setSettingsOpen } = app
  return {
    // 项目下拉 —— 仅草稿会话显示；已绑定项目的会话隐藏选择项（Composer 内判）。
    // 选项按**当前选中工作区**过滤（projectsOfWorkspace）；
    // 底行「＋ 新建/打开项目」→ composerAddProject（原生目录对话框 → add_project → 刷新）。
    projectSelectMode: draftTask && state.activeSessionId === DRAFT_SID,
    projectOptions: [
      { id: 0, name: '未指定项目' },
      ...projectsOfWorkspace(homeStore).map((p) => ({ id: p.project_id, name: p.display_name })),
    ],
    pendingProjectId,
    onPickProject: setPendingProjectId,
    onAddProject: composerAddProject,
    // 「@ 引用文件」：把「读文件」这一层接到 Z5 的 `@` 芯片。
    // 相对路径由后端按 project_id 解析到该项目目录（见 project_bridge.cpp::cmdReadTextFile）；
    // 失败一律抛 Error，由 Composer 转成 toast —— 不静默。
    projectId: focus.projectId,
    onRefRead: (path) => readTextFile({ projectId: focus.projectId, path }),
    // Z5 模型下拉底行 / 空库 chip：直达设置的「模型管理」页（tab='models'）。
    onOpenModelSettings: () => { setSettingsTab('models'); setSettingsOpen(true) },
}
}

// Composer 参数（会话级用户消息队列）。
function composerQueueProps(app, queueEditId, onQueueEdit) {
  const { queueRows, appQueue, appChat, state } = app
  return {
    // —— 会话级用户消息队列（待发项；面板挂在 composer 上方、输入框之上）——
    // 面板为空 ⇒ 组件不渲染（不占位）。
    queueRows,
    // 正在编辑的队列项 id（>0 ⇒ 输入框上方显示「发送将覆盖」提示）。
    queueEditId,
    onQueueEdit,
    // 插入：改成插入模式（等当前轮结束后作为信息补充并入下一轮）。
    onQueueInsert: appQueue.queueInsert,
    // 停止&插入：打断当前轮，并用这一条直接跑一轮（不走 FIFO 队首）。
    onQueueStopInsert: (item) => appChat.stopAndInsert(state.activeSessionId, item),
    // 删除：删掉这条待发项。
    onQueueDelete: appQueue.queueRemove,
    // 放弃编辑（队列项本身不动）。
    onQueueCancelEdit: appQueue.cancelEdit,
}
}

// 底栏提示（hint）参数。
function hintProps(app, counts) {
  const { focus, activeSession, model, proto } = app
  return {
    projectPath: focus.projectPath,
    sessionLabel: activeSession ? (activeSession.title || '未命名会话') : '未选择会话',
    round: model.round,
    steps: counts.tools,
    sessionDb: model.sessionDb,
    ready: !model.active,
    proto,
}
}

// 轨道（track）参数。
function trackProps(app, counts) {
  const { setProcOpen, setRuntimeOpen, auxTool, setAuxTool, setAuxOpen, auxTabs, setAuxTabs } = app
  return {
    counts,
    onOpenProcs: () => setProcOpen(true),
    // 启动器的「开」态 = 该卡片在页签条上（不是「当前激活」）。
    auxTabs,
    // 🔴 2026-11-01：启动器改成**开关**语义 —— 卡片没开就开，已开就关（关到空 ⇒ 辅助区整体收起）。
    onOpenAuxTab: (tool) => {
      const next = toggleAuxTab(auxTabs, auxTool, tool)
      setAuxTabs(next.tabs)
      setAuxTool(next.active)
      setAuxOpen(!!next.active)
    },
    // 「语言与版本」入口 ⇒ 打开 RuntimeManager 浮层。
    onOpenRuntime: () => setRuntimeOpen(true),
}
}

// 日志页（logs）参数。
function logsProps(app) {
  const { model, activeRound, setActiveRound, setPage, logFilter, setLogFilter, state, focus } = app
  const sid = state.activeSessionId
  const sess = sid ? state.sessions[sid] : null
  return {
    // 日志页的行 = 库内历史行 + 进程内实时行（runmodel.logRows 合并去重后给页面）。
    items: logRows(model),
    // 层级视图的树 = 库内消息/轮次/明细 + 实时行归位（runmodel.logTreeOf）。
    tree: logTreeOf(model),
    logDir: model.logDir,
    // 方框区按 (项目, 会话, 消息) 取数 ⇒ 项目 id 的口径与日志页刷新那条一致（会话行优先）。
    projectId: sess?.project_id ?? focus.projectId ?? 0,
    conversationId: sid || '',
    activeRound,
    onRound: (r) => { setActiveRound(r); if (r != null) setPage('log') },
    filter: logFilter,
    onFilter: setLogFilter,
}
}

