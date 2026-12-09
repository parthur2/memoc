// webui/src/app/useAppRuntime.js —— 冷启动 / home 判定 / 历史条数 / 默认会话 / 进程级事件 / 响应式档 / 运行模型。
// 从 App.jsx 拆出（单文件 30KB 红线）：函数体逐行原样搬，外部依赖靠签名解构注入。

import { useEffect, useRef } from 'react'
import { onAnyChatEvent } from '../lib/bridge'
import { startWsTransport, stopWsTransport } from '../lib/wsTransport'
import { createSession as createSessionAction, hydrateFromServer } from '../lib/sessions'
import { listProjects, findSession } from '../lib/projects'
// F5 刷新恢复：sessionStorage 记着刷新前停在哪个会话 ⇒ 冷启动找回来打开它。
import { loadActiveSessionId, saveActiveSessionId } from '../lib/activeSession'
import { useRunModels } from '../lib/useRunModels'
// 三块独立模块（App.jsx 保持 30 KB 红线）：消息工厂 / 流式缓冲 / 命令面板命令表。
// 全部与组件状态解耦 —— 前两者是纯函数，后者只吃传进去的动作。
import { HELLO_MSG } from '../lib/appMessages'
import { showToast } from '../lib/toast'
// v1.15.8：切换会话默认加载条数（ui.history_page_size）的读库通道（registry.db base_config）。
import { readUiConfig } from '../lib/uiconfig'
import { setLang } from '../lib/i18n'
import { loadViewerFont } from '../lib/viewerFont'
// Z5 模型下拉：可选项来自模型库（registry.db），口径见 providerApi.chatModelsOf 的注释。
// MODELS_CHANGED_EVENT = 设置页写库后的跨组件广播（统一通知机制），见 providerApi 的同名注释。
import { defaultChatModel, toModelOption } from '../lib/providerApi'
import { COMPACT_MQ, RAIL_MQ } from './appConsts'
import { attentionBeep, attentionNotice } from '../lib/attention'

function useRuntimeBoot(props) {
  const { homeDispatch, homeReady, homeStore, setHomeReady, setShowHome, showHome } = props

  // 冷启动：拉一次项目快照，决定进 Home 还是 chat。
  //   无项目（recents.length === 0）⇒ showHome = true；有项目 ⇒ false。
  //   只拉一次；失败也标记 ready（error 会在 Home 上可见；有项目时按「进 chat」处理，与旧行为一致）。
  useEffect(() => {
    let alive = true
    listProjects({ dispatch: homeDispatch })
      .catch(() => { /* 错误已进 homeStore.error；Home 会显示 */ })
      .finally(() => { if (alive) setHomeReady(true) })
    return () => { alive = false }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [])

  const homeProjects = homeStore.projectOrder.map((id) => homeStore.projects[id]).filter(Boolean)
  const homeRecents = homeProjects.slice().sort(
    (a, b) => (b.last_session_at || 0) - (a.last_session_at || 0) || (b.last_open_at || 0) - (a.last_open_at || 0))

  // 项目快照就绪后定档：无项目 → Home；有项目 → chat。
  useEffect(() => {
    if (!homeReady || showHome !== null) return
    setShowHome(homeRecents.length === 0)
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [homeReady])

  // v1.15.8：切换会话默认加载的最近消息条数 —— 真源 registry.db base_config 的
  // ui.history_page_size（默认 5，后端钳 [1,200]）。启动读一次；桥不可用（dev 预览）保持 5。
  // 同一份回包里带界面语言（ui.language）：启动即按它切界面文案（中文 ⇒ 国内镜像；英文 ⇒ GitHub 原址）。
  const histPageSizeRef = useRef(5)
  useEffect(() => {
    readUiConfig()
      .then((res) => {
        const v = parseInt(res?.values?.['ui.history_page_size'], 10)
        if (Number.isFinite(v) && v >= 1) histPageSizeRef.current = Math.min(v, 200)
        setLang(res?.values?.['ui.language'])
      })
      .catch(() => { /* dev 预览无桥：保持默认 5 */ })
  }, [])

  // v1.33.0：查看区（代码 / markdown 预览）统一字号 —— 真源 base_config 的 ui.viewer_font_px
  //   （默认 13.5，下限 13.5）。启动读一次，写进 CSS 变量 --viewer-font。
  useEffect(() => { loadViewerFont() }, [])

  return { histPageSizeRef, homeRecents }
}

// 首屏（进入 chat 后）：**优先恢复刷新前那条会话**，恢复不了才建一个默认会话。
//   · 只建一次（bootRef）：Home 里通过卡片/命令条建的会话不算「默认会话」。
//   · 🔴 F5 刷新恢复（2026-10-25）：刷新后 activeSessionId 为空 ⇒ 原实现会**新建一条空会话**，
function useRuntimeSession(props) {
  //   · 只有「有项目、进 chat」时才建（冷启动停在 Home 时不建 —— 会话必须有项目落点）。
  //     用户看到的是「对话接不上 + 多一条空会话」。现在先从 sessionStorage 里取刷新前的 sid，
  //     在项目快照里找到它就打开它（onOpenSession 会拉历史 + 对账 + 接管在跑的那一轮）。
  const { bootRef, dispatch, homeReady, homeStore, openSessionRef, setRailRefreshTick, showHome, stateRef } = props

  useEffect(() => {
    if (!homeReady || showHome === null) return
    // 停在 Home：不建会话
    if (showHome === true) return
    if (bootRef.current) return
    bootRef.current = true
    if (stateRef.current.activeSessionId == null) {
      const saved = loadActiveSessionId()
      const row = saved ? findSession(homeStore, saved) : null
      if (row) {
        // 恢复刷新前那条会话（openSessionRef 由 App.jsx 注入 —— useAppRuntime 拿不到 useAppActions 的函数）。
        openSessionRef.current(row)
      } else {
        // 🔴 必须等 create_session 真正落库(conversationlist 行)再 tick ——
        //   否则 Rail 重拉列表那一刻这条会话行还不存在，左栏照样没有这一行。
        // Rail 持**独立** project store（不是 homeStore）⇒ 这里新建的会话它看不见，
        // 左栏不会出现这条会话行（也就看不到后续的自动标题刷新）⇒ tick+1 通知 Rail 重拉。
        createSessionAction({
          dispatch,
          get state() { return stateRef.current },
          makeActive: true,
          initialMessage: HELLO_MSG,
        }).then(() => setRailRefreshTick((v) => v + 1)).catch(() => { /* 建会话失败不阻断首屏 */ })
      }
    }
    // 异步 hydrate C++ 端的列表（失败不影响本地）
    hydrateFromServer({ dispatch })
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [homeReady, showHome])
}

function useRuntimeFollow(props) {
  const { pendingHomeSendRef, sendMessage, state } = props

  // 记住当前停在哪个会话 ⇒ F5 刷新后能恢复到这条（见 activeSession.js 的口径）。
  useEffect(() => {
    const sid = state.activeSessionId
    if (!sid) return
    saveActiveSessionId(sid)
  }, [state.activeSessionId])

  // Home 命令条：会话就位后把待发文本发出去（先建会话、再发，避免落到别的会话）。
  useEffect(() => {
    if (!pendingHomeSendRef.current || !state.activeSessionId) return
    const t = pendingHomeSendRef.current
    pendingHomeSendRef.current = ''
    sendMessage(t)
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [state.activeSessionId])
}

// 进程级事件订阅（只挂一次）：schema（无 sid）/ attention（跨会话提示）/ session_meta（标题广播）。
// 这三条不能走 per-sid 的 useRunModels —— schema 根本不带 sid；attention 需要「用户在别的会话时也提醒」；
// session_meta 要落到 App 的会话 store（标题是会话级的，不是运行模型级）。
function useRuntimeEvents(props) {
  const { dispatch, homeDispatch, setProto, stateRef } = props

  useEffect(() => {
    return onAnyChatEvent((ev) => {
      switch (ev.t) {
        case 'schema': {
          setProto(Number(ev.proto) || 0)
          break
        }
        case 'attention': {
          const kind = ev.kind || ''
          const label = kind === 'done' ? '本轮完成'
            : kind === 'question' ? 'Agent 在等你回答'
              : kind === 'error' ? '某一步出错了'
                : '需要你看一眼'
          showToast(`提示：${label}`)
          // sound=true ⇒ 响一声（Web Audio 合成，无需权限）；已授权时顺带一条系统通知。
          if (ev.sound === true) { attentionBeep(); attentionNotice(label) }
          break
        }
        case 'session_meta': {
          // 标题广播。两个 store 都要进：
          //   · sessions store —— Conv/StatusBar 的会话模型（只填空标题，不覆盖用户手改）；
          //   · homeStore（projectReducer）—— Rail 侧栏列表的行模型（session/autoTitle 同口径），
          //     不进的话侧栏要等下次 list_projects 刷新才换标题。
          const sid = ev.sid
          const cur = sid ? stateRef.current.sessions[sid] : null
          if (cur && !cur.title && ev.title) dispatch({ type: 'rename', sid, title: ev.title })
          if (ev.title) homeDispatch({ type: 'session/autoTitle', conversationId: sid, title: ev.title })
          break
        }
        default: break
      }
    })
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [])
}

function useRuntimeTransport(props) {
  const { pollStateRef, pollTimerRef, setCompact, setRailNarrow } = props

  // WS 事件通道（一次）：问后端要端口 → 连上后由 WS 接管事件流。
  // 连不上/后端没启用 ⇒ 留在老的 CEF 桥通道（应用照常可用，不会哑掉）。
  useEffect(() => {
    startWsTransport()
    return () => stopWsTransport()
  }, [])

  // F2 兜底轮询 timer 卸载清理（StrictMode 双 mount 必需：mount→unmount→mount 期间
  // 上一次 mount 设的 setInterval 若不 clearInterval 会泄漏到下一次 mount，与新 timer 并行跑）。
  useEffect(() => {
    return () => {
      // Unmount: every sids timer must go, so iterate the map (a single clearPollTimer(sid)
      // would only clear one and leak the rest under StrictMode double-mount).
      for (const [, t] of pollTimerRef.current) clearInterval(t)
      pollTimerRef.current.clear()
      pollStateRef.current.clear()
    }
  }, [])

  // Compact 档（D65③：<900px）：收 Z-Aux、走紧凑 chrome。用 matchMedia 跟随窗口宽度。
  useEffect(() => {
    const mq = window.matchMedia(COMPACT_MQ)
    const sync = () => setCompact(mq.matches)
    sync()
    mq.addEventListener('change', sync)
    return () => mq.removeEventListener('change', sync)
  }, [])

  // D65③：<600px 收 Z0 Rail（独立断点，与 compact 互不牵连）。
  useEffect(() => {
    const mq = window.matchMedia(RAIL_MQ)
    const sync = () => setRailNarrow(mq.matches)
    sync()
    mq.addEventListener('change', sync)
    return () => mq.removeEventListener('change', sync)
  }, [])
}

function useRuntimeModels(props) {
  const { chatModels, modelBySession, state } = props

  const activeSession = state.activeSessionId ? state.sessions[state.activeSessionId] : null
  // 运行模型（per-sid：每个会话一份，切走不丢数据 —— 工具卡 / 轮号 / 计时都留在原会话上）。
  //   model     —— 当前 active 会话的那份（App.jsx 与 zone 组件零改动，名字不变）；
  //   modelFor  —— 任意 sid 的那一份（按 sid 取值用，后台会话也在里面）。
  // hydrateFeed：历史工具行回灌口（见 onOpenSession 的 restoreToolLogs）。
  // restoreRun：运行态恢复口（切回会话的对账：轮号 / 计时 / 是否在跑）。
  const { models, model, modelFor, elapsed, hydrateFeed, hydrateLogPage, restoreRun } = useRunModels(state.activeSessionId)

  // Z5 模型下拉的当前值：会话显式选过 ⇒ 用会话的；否则用「全局默认」（models 表 is_default=1
  // 的第一条，全库唯一；没有则列表第一条）。列表为空 ⇒ undefined ⇒ Composer 退回只读 chip、
  // 后端回落**模型库里的全局默认模型**。
  // 🔴 这里的值是**模型行主键 mid**（整数）—— 不是模型名字符串。
  const defaultChatModelId = defaultChatModel(chatModels)?.mid
  const activeModelId = modelBySession[state.activeSessionId] ?? defaultChatModelId
  const modelOptions = chatModels.map(toModelOption)

  return {
    activeModelId,
    activeSession,
    elapsed,
    hydrateFeed,
    hydrateLogPage,
    model,
    modelFor,
    modelOptions,
    models,
    restoreRun,
  }
}

export function useAppRuntime(props) {
  const boot = useRuntimeBoot(props)
  useRuntimeSession(props)
  useRuntimeFollow(props)
  const events = useRuntimeEvents(props)
  const transport = useRuntimeTransport(props)
  const models = useRuntimeModels(props)

  return {
    activeModelId: models.activeModelId,
    activeSession: models.activeSession,
    elapsed: models.elapsed,
    histPageSizeRef: boot.histPageSizeRef,
    homeRecents: boot.homeRecents,
    hydrateFeed: models.hydrateFeed,
    hydrateLogPage: models.hydrateLogPage,
    model: models.model,
    modelFor: models.modelFor,
    modelOptions: models.modelOptions,
    models: models.models,
    restoreRun: models.restoreRun,
  }
}