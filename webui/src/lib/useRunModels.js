// useRunModels.js —— per-sid 运行模型：每个会话一份，切走不丢数据（工具卡 / 轮号 / 计时都在）。
// 事件订阅对**每个已知 sid** 都挂一份（不只是当前会话）⇒ 后台会话的事件不丢。
// 与 useRunModel.js（单模型版）的差别：sid 变化不再 reset，改为按 sid 建模型 + 按 sid 路由。
import { useCallback, useEffect, useMemo, useReducer, useRef, useState } from 'react'
import { onAnyChatEvent, onChatEvent } from './bridge'
import { elapsedMs, initialRunModel, initialRunModels, modelsReducer } from './runmodel'

// 子 hook ①：事件订阅 —— 每个已知 sid 一份。
// 事件到来时**不能**重建订阅（否则每次事件都重订阅）⇒ 依赖用「sid 集合的稳定 key」。
function useModelEventFeed(dispatch, sidKey) {
  const subscribedRef = useRef(new Set())
  useEffect(() => {
    const sids = sidKey ? sidKey.split('|') : []
    subscribedRef.current = new Set(sids)
    const offs = sids.map((sid) => onChatEvent(sid, (ev) => dispatch({ type: 'ev', sid, ev })))
    return () => {
      subscribedRef.current = new Set()
      for (const off of offs) off()
    }
  }, [sidKey])
  // 未订阅 sid 的事件兜底：进程级通道能看到所有带 sid 的事件。已知 sid 走上面的 per-sid 订阅；
  // 这里只处理**还没订阅**的 sid（第一次见到 ⇒ 建模型 + 灌事件），免得头几条事件被丢掉。
  useEffect(() => {
    if (typeof onAnyChatEvent !== 'function') return undefined
    return onAnyChatEvent((ev) => {
      const sid = ev && ev.sid
      if (!sid || subscribedRef.current.has(sid)) return
      dispatch({ type: 'ev', sid, ev })
    })
  }, [])
}

// 子 hook ②：计时器 —— 任一 sid 在跑就推进「已运行时长」（后台会话的计时也要涨）。
function useRunClock(models, tick) {
  const runningRef = useRef(false)
  runningRef.current = Object.values(models.bySid).some((m) => m && m.active)
  useEffect(() => {
    const t = setInterval(() => { if (runningRef.current) tick((n) => n + 1) }, 1000)
    return () => clearInterval(t)
  }, [])
}

// 子 hook ③：回灌三件套（历史工具行 / 日志页 / 运行态）—— 签名与单模型版完全一致。
// targetSid 缺省 = 当前会话；显式给了就打到那个 sid（**非当前会话也能灌**）。
function useModelHydration(dispatch, activeSid) {
  const sidRef = useRef(activeSid)
  sidRef.current = activeSid
  // 🔴 空判**必须算上 tree**：一次没有工具调用、也没步骤清单的会话，五者全空 ⇒
  //   整次回灌被丢掉 ⇒ 日志页的层级树永远拿不到（只剩实时行）。
  const hydrateFeed = useCallback((rows, targetSid) => {
    const s = targetSid || sidRef.current
    if (!s || !rows) return
    if (!(rows.feed?.length || rows.logs?.length || rows.alerts?.length || rows.tasksteps || rows.tree)) return
    dispatch({ type: 'hydrateFeed', sid: s, rows })
  }, [])
  // 日志页专用：只换 dbLogs + dbTree（不碰 feed —— 历史行与实时行 key 不撞，一起留会让工具卡翻倍）。
  const hydrateLogPage = useCallback((rows, targetSid) => {
    const s = targetSid || sidRef.current
    if (!s || !rows) return
    // 🔴 subs 也要算进来：只有子 Agent 终态时（中断后的那一轮）日志与树可能都空
    //    ⇒ 不放行 ⇒ 子 Agent 的「已中断」状态永远回灌不进来。
    if (!(rows.logs?.length || rows.tree || rows.subs?.length)) return
    dispatch({ type: 'hydrateLogPage', sid: s, rows })
  }, [])
  // 运行态恢复（切回会话的对账结果）：轮号 / 计时起点 / 是否在跑。
  const restoreRun = useCallback((run, targetSid) => {
    const s = targetSid || sidRef.current
    if (!s || !run) return
    dispatch({ type: 'restoreRun', sid: s, run })
  }, [])
  return { hydrateFeed, hydrateLogPage, restoreRun }
}

export function useRunModels(activeSid) {
  const [models, dispatch] = useReducer(modelsReducer, undefined, initialRunModels)
  const [, tick] = useState(0)
  // 已知 sid 集合（bySid 的键）⇒ 排序拼串当依赖：集合不变则 key 不变 ⇒ 订阅不重建。
  const sidKey = useMemo(() => Object.keys(models.bySid).sort().join('|'), [models])
  // 当前会话变了 ⇒ 确保它的模型存在（**不重置**已存在的：切走再切回数据还在）。
  useEffect(() => {
    if (!activeSid) return
    dispatch({ type: 'ensure', sid: activeSid })
  }, [activeSid])
  useModelEventFeed(dispatch, sidKey)
  useRunClock(models, tick)
  const { hydrateFeed, hydrateLogPage, restoreRun } = useModelHydration(dispatch, activeSid)
  // 空模型缓存：某个 sid 还没有模型时给一份初始态模型（不是 undefined ⇒ 组件不用判空）。
  const emptyRef = useRef(new Map())
  const modelFor = useCallback((sid) => {
    const key = sid || ''
    const hit = models.bySid[key]
    if (hit) return hit
    if (!emptyRef.current.has(key)) emptyRef.current.set(key, initialRunModel(key))
    return emptyRef.current.get(key)
  }, [models])
  const model = modelFor(activeSid)
  return {
    models, model, modelFor, elapsed: elapsedMs(model), hydrateFeed, hydrateLogPage, restoreRun,
  }
}
