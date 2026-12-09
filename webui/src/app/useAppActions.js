// webui/src/app/useAppActions.js —— 壳体回调 / 顶部翻页 / 工具行恢复 / 新建任务 / Home 落点动作。
// 从 App.jsx 拆出（单文件 30KB 红线）：函数体逐行原样搬，外部依赖靠签名解构注入。

import { useCallback, useEffect, useRef, useState } from 'react'
import { makeSession, makeSessionId } from '../lib/sessions'
import { loadSessionHistory, loadSessionLogs, loadSessionSubagents, loadSessionTree, setWindowProjectTitle, listProjects, addProject, createSessionInProject, pickFolder } from '../lib/projects'
// Composer 草稿（每会话：文本 / 附件 / 图片）的持久化侧：防抖落库、切会话前 flush、开库读回。
// 真源 = conversationlist.config.$.composer（见 lib/drafts.js 文件头）。
import { emptyDraft } from '../lib/drafts'
// 切回会话的对账与补齐：库里最新一页 + 后端状态 → 合并消息 / 恢复运行态（纯函数，见 lib/sessionRestore.js）。
import { planSessionRestore } from '../lib/sessionRestore'
import { textOf } from '../lib/chunkText'
import { bridgeChatStatus } from '../lib/bridge'
import { onWsGap } from '../lib/wsTransport'
import { dbLogsToLogRows, DB_LOG_TYPES, DB_LOG_MAX } from '../lib/logRows'
// 一次会话回灌要用的五份库内数据（工具行 / 步骤 / 日志 / 树 / 子 Agent）—— 独立模块（30KB 红线）。
import { fetchSessionRows, toHydrateRows } from './sessionRows'
// 三块独立模块（App.jsx 保持 30 KB 红线）：消息工厂 / 流式缓冲 / 命令面板命令表。
// 全部与组件状态解耦 —— 前两者是纯函数，后者只吃传进去的动作。
import { historyMsg } from '../lib/appMessages'
import { showToast } from '../lib/toast'
import { onTrayAction } from '../lib/trayBridge'
import { DRAFT_SID } from './appConsts'

// 切回会话时的「对账 + 补齐」（用户 2026-10-24 追问：断开会话后如何确保恢复对话内容）。
// 做三件事：① 查后端 chat_status（真实状态）⇒ 恢复运行态（轮号 / 计时 / 在跑标志）；
// 🔴 不改后端契约：chat_status / load_session_history 都是既有薄命令，回包字段也够用。

function useSessionReconcile(props) {
  //   ② 拉库里最新一页与本地消息对账 ⇒ 补上「完成事件丢失」时丢掉的最终正文；
  //   ③ 后端已结束且库里正文更全 ⇒ 收掉本地假的「运行中」。
  const { dispatch, histPageSizeRef, reattachRun, restoreRun, stateRef } = props

  async function reconcileSession(session, cid, tree) {
    if (!cid) return
    try {
      const [statusRes, hist] = await Promise.all([
        bridgeChatStatus(cid).catch(() => null),
        loadSessionHistory({
          projectId: session.project_id,
          conversationId: cid,
          maxMsgs: histPageSizeRef.current,
        }).catch(() => null),
      ])
      const cur = stateRef.current.sessions[cid]
      if (!cur) return
      const status = statusRes?.status || 'idle'
      const plan = planSessionRestore({
        status,
        typing: !!cur.typing,
        localMessages: cur.messages || [],
        dbMessages: (hist?.messages || []).map(historyMsg),
        tree,
      })
      if (plan.messages) dispatch({ type: 'mergeMessages', sid: cid, messages: plan.messages })
      if (plan.typing !== undefined && plan.typing !== !!cur.typing) {
        dispatch({ type: 'setTyping', sid: cid, typing: plan.typing })
      }
      if (plan.run) restoreRun(plan.run, cid)
      // 🔴 接管「还在跑」的那一轮（F5 刷新后 / 切回一个在跑的会话）：
      //   后端说这一轮还在跑，但前端这边没有流式上下文（刷新后内存全丢）⇒ 重新挂一个占位，
      //   并让服务端把**当前轮**的事件补发回来 ⇒ 界面上的正文是连续的，不是半截。
      //   🔴 必须放在 mergeMessages 之后：merge 会整体替换 messages 数组 ⇒ 先接管再合并会把占位消息冲掉。
      if ((status === 'running' || status === 'cancelling') && reattachRun) reattachRun(cid)
    } catch (e) {
      // 对账失败**只影响补齐**（界面退回「不清空 + 从库补工具行」的旧行为），绝不影响会话打开。
      // eslint-disable-next-line no-console
      console.warn('[app] 切回对账失败（内容不补齐，不影响会话）:', e?.message)
    }
  }

  return { reconcileSession }
}

// 按 sid 对账一次：后端自动续跑（队列消费）时后端已经起了新一轮 ⇒ 这里接管它。
// 🔴 队列调度归后端 ⇒ 前端不再自己消费队列；「后端起的那一轮」靠这条对账接进来。
function useReconcileBySid(props, reconcileSession) {
  const { focusRef, stateRef } = props

  async function reconcileSessionBySid(cid) {
    const s = stateRef.current.sessions[cid]
    if (!s) return
    const projectId = s.project_id ?? focusRef.current.projectId ?? 0
    await reconcileSession({ ...s, project_id: projectId }, cid)
  }

  return { reconcileSessionBySid }
}

// 历史回灌（问题2）：toolcalls 里每个完成的工具调用一行 → feed 回灌。
// 🔴 任务步骤（tasksteps）也在这一步回灌，且**两条打开路径都必须走这里**：
// 🔴 日志页的**层级树**（消息 → 轮次 → 明细）另走 load_session_tree：

function useSessionRestore(props) {
  const { focusRef, hydrateFeed, stateRef } = props
  const { reconcileSession } = useSessionReconcile(props)
  const { reconcileSessionBySid } = useReconcileBySid(props, reconcileSession)

  // WS 缺口：服务端说某 sid 的事件已被淘汰、**永久丢失** ⇒ 转 DB 对账把内容补回来。
  // （流是快的、库是准的：丢的那段用库里的一页补齐。）
  useEffect(() => {
    return onWsGap(({ sid }) => {
      const s = stateRef.current.sessions[sid]
      const projectId = s?.project_id ?? focusRef.current.projectId ?? 0
      reconcileSession({ ...(s || {}), project_id: projectId }, sid)
    })
  }, [])

  async function restoreToolLogs(session, cid) {
    if (session?.project_id == null || !cid) return
    try {
      const rows = await fetchSessionRows(session, cid)
      // 会话可能已被销毁 / 切走：hydrateFeed 内部用 targetSid 对照 reducer 的 sid 校验，
      // 不符则挂 _hydrate 或丢弃，不会污染当前会话。
      hydrateFeed(toHydrateRows(rows), cid)
      await reconcileSession(session, cid, rows.tree)
    } catch (e) {
      // eslint-disable-next-line no-console
      console.warn('[app] load_session_logs 失败（工具行不恢复，不影响会话）:', e?.message)
    }
  }

  return { reconcileSession, reconcileSessionBySid, restoreToolLogs }
}

// 慢路径的「拉历史」：只拉最近 N 条（v1.15.8）；失败**不阻断**（空会话照样能继续发消息），
// 但要在 console 留痕便于排查。
async function loadHistoryFor(props, session, cid) {
  const { dispatch, histPageSizeRef, stateRef } = props
  try {
    const hist = await loadSessionHistory({
      projectId: session.project_id,
      conversationId: cid,
      maxMsgs: histPageSizeRef.current,
    })
    // 期间该会话可能已被销毁（用户点了删除）→ 不再 dispatch，避免污染已删条目
    if (stateRef.current.sessions[cid]) {
      dispatch({
        type: 'hydrateMessages', sid: cid,
        messages: hist.messages.map(historyMsg), hasMore: hist.hasMore,
      })
    }
  } catch (e) {
    // eslint-disable-next-line no-console
    console.warn('[app] load_session_history 失败（该会话以空历史打开）:', e?.message)
  }
}

// 历史在途标记（按会话）：慢路径拉历史期间对话区显示「正在读历史…」。
// 🔴 历史走后端后台线程（不阻塞 UI）⇒ 取数期间界面必须给反馈，不能干等。
function useHistLoadingFlags() {
  const [histLoadingSids, setHistLoadingSids] = useState(() => new Set())
  function markHistLoading(cid) {
    setHistLoadingSids((prev) => new Set(prev).add(cid))
  }
  function clearHistLoading(cid) {
    setHistLoadingSids((prev) => {
      const next = new Set(prev)
      next.delete(cid)
      return next
    })
  }
  return { histLoadingSids, markHistLoading, clearHistLoading }
}

function useSessionOpenPaths(props, restore) {
  const { dispatch, ensureDraftLoaded } = props
  const { restoreToolLogs } = restore
  const { histLoadingSids, markHistLoading, clearHistLoading } = useHistLoadingFlags()

  // 快路径：内存里已有该会话条目 ⇒ 切过去 + 回灌工具行 + 读草稿。
  function openSessionFastPath(session, cid) {
    dispatch({ type: 'switch', sid: cid })
    // 会话条目已存在但项目 id 可能还是空的（本地建的会话没带项目）⇒ 补上。
    // 🔴 待发队列按会话自己的项目找库 ⇒ 缺这个字段只能回落焦点项目（刷新后会落空）。
    if (session?.project_id !== undefined && session?.project_id !== null) {
      dispatch({ type: 'setSessionProject', sid: cid, projectId: session.project_id })
    }
    // 快路径同样要回灌：useRunModel 在 sid 切换时会 reset（feed/steps 清零），
    // 不补这一次，切走再切回工具行就没了。
    restoreToolLogs(session, cid)
    // 草稿同理：内存有就立刻显示，没有才问库（不阻塞切换）。
    ensureDraftLoaded(cid, session.project_id)
  }

  // 慢路径：本地没有该会话 ⇒ 建空壳 + 拉历史 + 回灌工具行。
  async function openSessionSlowPath(session, cid) {
    // 本地没有 → 建空壳 + 设为 active
    dispatch({
      type: 'create',
      session: makeSession({ id: cid, title: session.title || '', projectId: session.project_id }),
      makeActive: true,
    })
    // 草稿 / 会话模型（config.$.composer / $.model_id）—— 与历史并行，读不到就当空草稿。
    ensureDraftLoaded(cid, session.project_id)
    // 拉历史：失败**不阻断**（空会话照样能继续发消息），但要在 console 留痕便于排查。
    // v1.15.8：只拉**最近 N 条**（N = ui.history_page_size，默认 5），更早的靠顶部翻页加载。
    // 注：任务步骤（tasksteps）**不在这里取** —— 它有独立的薄命令 load_session_tasksteps，
    //   两条打开路径（快/慢）统一在 restoreToolLogs 里取，避免「只有首开拿得到」的分裂口径。
    markHistLoading(cid)
    try {
      await loadHistoryFor(props, session, cid)
    } finally {
      clearHistLoading(cid)
    }
    restoreToolLogs(session, cid)
  }

  return { openSessionFastPath, openSessionSlowPath, histLoadingSids }
}

function useSessionOpen(props, paths) {
  const { flushDraftOf, focusRef, setDraftTask, setFocus, stateRef } = props
  const { openSessionFastPath, openSessionSlowPath } = paths

  // ① Rail 打开/新建会话 → 切到该会话（库里已有但本地没加载过的，顺带拉历史）+ 记项目信息
  // 🔴 会话身份统一用 conversation_id（= Rail 的库行 id）：
  //    App 的 sessions store 是内存态，Rail 的库行是持久态，两边靠**同一个 cid** 对齐 ——
  async function onOpenSession(session) {
    //
    //    Rail 的 create_session_in_project 就是拿这个 cid 落库的（见 lib/projects.js 文件头 D12 ②）。
    //    若本地还没有这条会话，就建一个空壳并设为 active（id 用同一个 cid），再拉历史填充。
    const cid = session?.conversation_id
    // 切走前先落库上一个会话的草稿：防抖窗口内的输入只有这一刻能被保存，
    // 切完再写就会写到新会话上（pid/sid 都变了）。
    flushDraftOf(stateRef.current.activeSessionId)
    const nextFocus = {
      session,
      projectId: session?.project_id ?? null,
      projectName: session?.project_name || '',
      projectPath: session?.project_path || '',
    }
    setFocus(nextFocus)
    // 🔴 v1.15.3：同步刷 ref —— 草稿物化后紧接着就 sendMessage（不等同一次 render），
    // 只靠 setFocus 的话 sendMessage 读到的仍是旧项目，chat_start 会漏带 project_id。
    focusRef.current = nextFocus
    // 打开任何真实会话（有 cid）都退出草稿态 —— 草稿没有入口可以切回，
    // 留着标记会让下次发送误走落库路径（尽管 DRAFT_SID 比对也在兜底）。
    if (cid) setDraftTask(false)
    // M9：把窗口标题改成「memoc — <项目名>」。fire-and-forget，失败不打断会话打开。
    setWindowProjectTitle({ projectName: session?.project_name || '' })
    if (!cid) return
    if (stateRef.current.sessions[cid]) {
      openSessionFastPath(session, cid)
      return
    }
    await openSessionSlowPath(session, cid)
  }

  function onNewSession(projectId, session) { onOpenSession(session) }

  return { onNewSession, onOpenSession }
}

function useOlderMessages(props) {
  const { dispatch, focusRef, histPageSizeRef, stateRef } = props

  // 顶部翻页（v1.15.8）：Conv 滚到顶时触发 → 拿当前最旧一条消息的 dbId（messagelist.id）
  // 当游标向前取一页（条数同 histPageSizeRef）。同会话在途不重复发；
  // 游标缺失（全是本地实时消息，不可能有更早库历史）直接不请求。
  const loadingOlderRef = useRef(new Set())
  const [loadingOlderSids, setLoadingOlderSids] = useState(() => new Set())
  const loadOlderMessages = useCallback(async (sid) => {
    if (!sid) return
    const session = stateRef.current.sessions[sid]
    if (!session?.histHasMore) return
    if (loadingOlderRef.current.has(sid)) return
    const cursor = (session.messages || []).find((m) => m.dbId > 0)?.dbId
    if (!cursor) return
    loadingOlderRef.current.add(sid)
    setLoadingOlderSids((prev) => new Set(prev).add(sid))
    try {
      const res = await loadSessionHistory({
        projectId: focusRef.current.projectId,
        conversationId: sid,
        maxMsgs: histPageSizeRef.current,
        beforeId: cursor,
      })
      if (stateRef.current.sessions[sid]) {
        dispatch({
          type: 'prependMessages', sid,
          messages: res.messages.map(historyMsg), hasMore: res.hasMore,
        })
      }
    } catch (e) {
      // eslint-disable-next-line no-console
      console.warn('[app] 加载更早消息失败:', e?.message)
    } finally {
      loadingOlderRef.current.delete(sid)
      setLoadingOlderSids((prev) => {
        const next = new Set(prev)
        next.delete(sid)
        return next
      })
    }
  }, [])

  return { loadOlderMessages, loadingOlderSids }
}

function useSessionLogs(props) {
  const { focusRef, hydrateLogPage, stateRef } = props

  // 日志页的库内数据刷新（切到「日志」页 / 一轮跑完时各触发一次）。
  // 🔴 为什么必须重拉：层级树是**库里的快照** ⇒ 刚跑完的那一轮在落库前拉不到，
  // 🔴 为什么只换日志页的两份数据（dbLogs + dbTree），不碰 feed / 告警 / 步骤：
  async function refreshSessionLogs(cid) {
    //    树会停在「还没有库里的历史」⇒ 跑完进日志页看不到这一轮的层级与占用百分比。
    //    feed 要的是「实时 + 历史按去重标签配对后的一份」；日志页要的是**库里的快照**
    //    ⇒ 两者语义不同，日志页刷新走独立通道，不碰 feed / 告警 / 步骤。
    const sid = cid || stateRef.current.activeSessionId
    if (!sid || sid === DRAFT_SID) return
    const s = stateRef.current.sessions[sid]
    // 项目 id：会话行上带的优先（Rail 打开的会话），否则用当前 focus 的项目，再否则未指定项目(0)。
    const projectId = s?.project_id ?? focusRef.current.projectId ?? 0
    try {
      const [dbLogs, tree, subs] = await Promise.all([
        loadSessionLogs({
          projectId,
          conversationId: sid,
          types: DB_LOG_TYPES,
          max: DB_LOG_MAX,
        }).catch(() => []),
        loadSessionTree({ projectId, conversationId: sid }).catch(() => null),
        // 子 Agent 的历史（子 Agent 区块挂在派生它的那一轮之下）⇒ 日志页也要能刷出它。
        loadSessionSubagents({ projectId, conversationId: sid }).catch(() => ({ agents: [] })),
      ])
      const rows = { logs: dbLogsToLogRows(dbLogs) }
      if (tree) rows.tree = tree
      rows.subs = subs.agents || []
      hydrateLogPage(rows, sid)
    } catch (e) {
      // eslint-disable-next-line no-console
      console.warn('[app] 日志页库内数据刷新失败（日志页保留上一次的数据）:', e?.message)
    }
  }

  return { refreshSessionLogs }
}

function useProjectOps(props) {
  const { homeDispatch, homeStore, setPendingProjectId } = props

  // Composer 项目下拉底行「＋ 新建/打开项目」→ 原生目录对话框选目录 → add_project
  // 新项目登记成功后**自动选中**它 —— 用户从「新建/打开项目」进来意图明确就是发到这个项目，
  // 不回填的话 pendingProjectId 停在 0，发送即落 inbox「未指定项目」（2026-10-17 用户报障）。
  async function composerAddProject() {
    // 登记进**当前选中工作区** → 重拉列表刷新下拉。用户取消（path 为空）静默收场（不是错误）。
    let r
    try {
      r = await pickFolder({ title: '选择项目目录' })
    } catch (e) {
      showToast(`打开目录选择失败：${(e && e.message) || e}`)
      return
    }
    const path = (r && r.path) || ''
    if (!path) return
    try {
      const p = await addProject({
        dispatch: homeDispatch, path, displayName: '', workspaceId: homeStore.activeWorkspaceId,
      })
      showToast(`已添加项目「${(p && p.display_name) || path}」`)
      if (p && p.project_id != null) setPendingProjectId(p.project_id)
      await listProjects({ dispatch: homeDispatch })
    } catch (e) {
      showToast(`添加项目失败：${(e && e.message) || e}`)
    }
  }

  // Rail 切工作区 → 重拉 homeStore。后端 list_projects 回**真值** activeWorkspaceId
  //（cmdSetActiveWorkspace 写入 db::activeWorkspace），homeStore 据此与 Rail 的选择收敛到同源。
  function onWorkspaceChanged() {
    listProjects({ dispatch: homeDispatch }).catch(() => {})
  }

  return { composerAddProject, onWorkspaceChanged }
}

function useDraftTask(props, open) {
  const { draftProjectRef, draftsRef, homeDispatch, homeStore, pendingProjectId, setDraftTask, setDrafts, setRailRefreshTick } = props
  const { onOpenSession } = open

  // 草稿落库：按 pendingProjectId 建真会话并打开。失败返回 null（草稿保留，输入不丢）。
  // 成功返回新 cid —— 调用方要用它清草稿（此刻 stateRef 里的 activeSessionId 不保证已更新）。
  // 🔴 cid 与 App 的 session store 用**同一个** makeSessionId —— 对齐 D12② 同一约束。
  async function materializeDraft() {
    const pid = pendingProjectId || 0
    const cid = makeSessionId()
    let s
    try {
      s = await createSessionInProject({ dispatch: homeDispatch, projectId: pid, conversationId: cid })
    } catch (e) {
      showToast(`新建会话失败：${(e && e.message) || e}`)
      return null
    }
    // 草稿会话里已经写好的内容（文本/附件/图片）要跟着搬进真会话：
    // 否则切到新 cid 时 ensureDraftLoaded 读到的是空草稿，用户眼前的内容会当场消失。
    const carry = draftsRef.current[DRAFT_SID]
    if (carry) {
      draftsRef.current = { ...draftsRef.current, [cid]: carry }
      setDrafts(draftsRef.current)
      draftProjectRef.current.set(cid, pid)
    }
    const p = pid > 0 ? homeStore.projects[pid] : null
    await onOpenSession({
      ...(s || { conversation_id: cid }),
      project_id: pid,
      project_name: pid > 0 ? (p?.display_name || '') : '未指定项目',
      project_path: pid > 0 ? (p?.path || '') : '',
    })
    // 草稿已物化 —— ①清 draftTask（防止状态残留）②tick+1 通知 Rail 重拉列表，
    // 左栏（含 inbox 组）立即出现这条新会话行。③丢掉伪 sid 上的草稿（下次「新建任务」应是空的）。
    if (carry) {
      const { [DRAFT_SID]: _dropped, ...rest } = draftsRef.current
      draftsRef.current = rest
      setDrafts(rest)
    }
    setDraftTask(false)
    setRailRefreshTick((v) => v + 1)
    return cid
  }

  return { materializeDraft }
}

function useComposerSend(props, draft) {
  const { clearDraft, draftTask, sendMessage, stateRef } = props
  const { materializeDraft } = draft

  // Composer 发送入口（草稿在此拦截）：先落库换真 cid，再走正常 sendMessage；
  // 🔴 清草稿用的是**返回的 cid**，不是 stateRef.activeSessionId ——
  // 🔴 editId > 0 ⇒ 这条是「编辑队列项」：发送时覆盖原项（而不是新增一条）。
  async function handleComposerSend(v, imgs, editId = 0) {
    // 落库失败不清草稿（输入保留，用户改选项目重试）。
    //    materializeDraft 里刚 dispatch 完，此刻 ref 里的 active 可能还是 DRAFT_SID。
    let sid = stateRef.current.activeSessionId
    if (draftTask && sid === DRAFT_SID) {
      sid = await materializeDraft()
      if (!sid) return
    }
    // 内容已交给 sendMessage ⇒ 草稿清空并落库删键（后端把 $.composer 去掉）。
    clearDraft(sid)
    // sid 一并带过去：草稿刚物化时 stateRef 里的 active 可能还没更新（渲染未到）。
    sendMessage(v, imgs, editId, sid)
  }

  return { handleComposerSend }
}

function useNewTask(props) {
  const { bootRef, dispatch, draftsRef, flushDraftOf, homeDispatch, setDraftTask, setDrafts, setPage, setPendingProjectId, setShowHome, stateRef } = props
  const newTaskRef = useRef(null)

  // ==================== 新建任务（草稿会话）====================

  // Rail 段B 顶部「＋ 新建任务」→ 打开一条**草稿会话**（未绑定项目，伪 sid DRAFT_SID）。
  // 草稿不落库、不建后端通道；用户在 Composer 下拉选好项目、发送第一条消息时才落库
  // （materializeDraft → create_session_in_project，pid=0 = 未指定项目 inbox）。
  function onNewTask() {
    // 切走前落库当前会话草稿；「新建任务」自身给一张空白草稿（伪 sid 上也一样）。
    flushDraftOf(stateRef.current.activeSessionId)
    draftsRef.current = { ...draftsRef.current, [DRAFT_SID]: emptyDraft() }
    setDrafts(draftsRef.current)
    setShowHome(false)
    bootRef.current = true
    // 刷新项目快照：Composer 项目下拉的选项来自 homeStore（顺带拿到 Rail 里刚加的项目）。
    listProjects({ dispatch: homeDispatch }).catch(() => {})
    setPendingProjectId(0)
    setDraftTask(true)
    if (stateRef.current.sessions[DRAFT_SID]) dispatch({ type: 'switch', sid: DRAFT_SID })
    else dispatch({ type: 'create', session: makeSession({ id: DRAFT_SID, title: '新任务' }), makeActive: true })
    setPage('chat')
  }

  newTaskRef.current = onNewTask
  // 托盘右键菜单「新建任务」⇒ 与 Rail 段B 顶部按钮同一条动作（开草稿任务并切过去）。
  useEffect(() => onTrayAction((a) => {
    if (a === 'newTask' && newTaskRef.current) newTaskRef.current()
  }), [])

  return { onNewTask }
}

function useHomeSessions(props, open) {
  const { bootRef, homeDispatch, pendingHomeSendRef, setPage, setShowHome } = props
  const { onOpenSession } = open

  // 在指定项目下开新会话（真落库，与 Rail 的「＋」同一条命令；cid 与 App 会话 store 同一个）。
  async function homeNewSession(project) {
    setShowHome(false)
    bootRef.current = true
    const cid = makeSessionId()
    let s
    try {
      s = await createSessionInProject({ dispatch: homeDispatch, projectId: project.project_id, conversationId: cid })
    } catch (e) {
      showToast(`新建会话失败：${(e && e.message) || e}`)
      return null
    }
    const convId = s?.conversation_id || cid
    homeDispatch({ type: 'open/add', conversationId: convId })
    await onOpenSession({
      ...(s || { conversation_id: convId }),
      project_id: project.project_id,
      project_name: project.display_name,
      project_path: project.path,
    })
    setPage('chat')
    return convId
  }

  // 命令条：在**最近使用的项目**下开新会话并发送这条指令。
  async function homeCommand(project, text) {
    const sid = await homeNewSession(project)
    if (sid) pendingHomeSendRef.current = text
  }

  return { homeCommand, homeNewSession }
}

function useHomeActions(props, open, sessions) {
  const { bootRef, homeDispatch, homeStore, setPage, setShowHome } = props
  const { onOpenSession } = open
  const { homeNewSession } = sessions

  // ---- HomeView（§5.3）的三个落点动作 ----
  // 点最近项目卡片：有会话就打开最近一条，没有就新开一条。
  function onHomeOpenProject(project) {
    setShowHome(false)
    bootRef.current = true
    const list = (homeStore.sessionsByProject[project.project_id] || []).slice()
      .sort((a, b) => (b.updated_at || 0) - (a.updated_at || 0))
    if (list.length) {
      onOpenSession({
        ...list[0],
        project_id: project.project_id,
        project_name: project.display_name,
        project_path: project.path,
      })
      setPage('chat')
    } else {
      homeNewSession(project)
    }
  }

  // Home 的「添加项目」：走与 Rail 同一 add_project 命令；勾了「同时建会话」就顺手建。
  async function homeAddProject({ path, displayName, alsoCreate }) {
    try {
      const p = await addProject({
        dispatch: homeDispatch, path, displayName, workspaceId: homeStore.activeWorkspaceId,
      })
      showToast(`已添加项目「${p?.display_name || path}」`)
      if (alsoCreate && p) homeNewSession(p)
    } catch (e) {
      showToast(`添加失败：${(e && e.message) || e}`)
    }
  }

  function homeRetry() {
    listProjects({ dispatch: homeDispatch }).catch(() => { /* 错误回到 homeStore.error 显示 */ })
  }

  return { homeAddProject, homeRetry, onHomeOpenProject }
}

function useContinueRun(props) {
  const { activeSession, sendMessage } = props

  // ② 继续 / 放弃本轮（Conv 的 .askcard）
  const lastUserText = textOf([...(activeSession?.messages || [])].reverse().find((m) => m.role === 'user')?.content)
  const continueRun = useCallback(() => { if (lastUserText) sendMessage(lastUserText) },
    // sendMessage 是稳定引用以外的闭包（依赖 ref），这里只按文本长度变化重建
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [lastUserText])

  return { continueRun }
}

export function useAppActions(props) {
  // ==================== 壳体回调 ====================
  const restore = useSessionRestore(props)
  const paths = useSessionOpenPaths(props, restore)
  const open = useSessionOpen(props, paths)
  const older = useOlderMessages(props)
  const logs = useSessionLogs(props)
  const projectOps = useProjectOps(props)
  const draft = useDraftTask(props, open)
  const composerSend = useComposerSend(props, draft)
  const newTask = useNewTask(props)
  const homeSessions = useHomeSessions(props, open)
  const homeActions = useHomeActions(props, open, homeSessions)
  const cont = useContinueRun(props)

  // ③ Z7 工具链入口 → ProcessView 浮层（进程树）
  //    ⚠ 有意差异：设计稿 Z7 的 6 个入口里没有「进程树」，而 ProcessView 是既有可用功能
  //    （走 bridge 的 get_proc_tree）。暂挂在「工具链」这一格，等拍板后移动或删除。
  return {
    composerAddProject: projectOps.composerAddProject,
    continueRun: cont.continueRun,
    handleComposerSend: composerSend.handleComposerSend,
    histLoadingSids: paths.histLoadingSids,
    homeAddProject: homeActions.homeAddProject,
    homeCommand: homeSessions.homeCommand,
    homeNewSession: homeSessions.homeNewSession,
    homeRetry: homeActions.homeRetry,
    loadOlderMessages: older.loadOlderMessages,
    loadingOlderSids: older.loadingOlderSids,
    onHomeOpenProject: homeActions.onHomeOpenProject,
    onNewSession: open.onNewSession,
    onNewTask: newTask.onNewTask,
    onOpenSession: open.onOpenSession,
    onWorkspaceChanged: projectOps.onWorkspaceChanged,
    reconcileSessionBySid: restore.reconcileSessionBySid,
    refreshSessionLogs: logs.refreshSessionLogs,
  }
}