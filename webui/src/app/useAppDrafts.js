// webui/src/app/useAppDrafts.js —— Composer 草稿的四个动作 + 卸载前 flush。
// 从 App.jsx 拆出（单文件 30KB 红线）：函数体逐行原样搬，外部依赖靠签名解构注入。

import { useEffect } from 'react'
// Composer 草稿（每会话：文本 / 附件 / 图片）的持久化侧：防抖落库、切会话前 flush、开库读回。
// 真源 = conversationlist.config.$.composer（见 lib/drafts.js 文件头）。
import {
  emptyDraft, schedulePersist, flushNow as flushDraftNow, loadPersisted as loadPersistedDraft,
} from '../lib/drafts'
import { DRAFT_SID } from './appConsts'

function useDraftActions(props) {
  const { draftsRef, projectOfDraft, setDrafts } = props

  // 改某会话草稿并排队落库（patch 只传变化字段）。ref 先改再 setState：
  // 同一 tick 里连续输入 / 紧接着 flush 都能读到最新值（setState 是异步的）。
  function patchDraft(sid, patch) {
    if (!sid) return
    const next = { ...(draftsRef.current[sid] || emptyDraft()), ...patch }
    draftsRef.current = { ...draftsRef.current, [sid]: next }
    setDrafts(draftsRef.current)
    if (sid === DRAFT_SID) return
    schedulePersist(sid, projectOfDraft(sid), next)
  }

  // 发送成功：清空内存草稿 + 立刻落库（后端删掉 $.composer 键，不给会话留空草稿）。
  function clearDraft(sid) {
    if (!sid) return
    draftsRef.current = { ...draftsRef.current, [sid]: emptyDraft() }
    setDrafts(draftsRef.current)
    if (sid === DRAFT_SID) return
    flushDraftNow(sid, projectOfDraft(sid), emptyDraft())
  }

  // 切走会话前必须调用 —— 防抖窗口内的输入只能在这里落库，否则写到下一个会话上。
  function flushDraftOf(sid) {
    if (!sid || sid === DRAFT_SID) return
    const d = draftsRef.current[sid]
    if (!d) return
    flushDraftNow(sid, projectOfDraft(sid), d)
  }

  return { clearDraft, flushDraftOf, patchDraft }
}

function useDraftLoader(props) {
  const { draftProjectRef, draftsRef, projectOfDraft, setDrafts, setModelBySession } = props

  // 打开会话：内存没有该 sid 的草稿时从库里读回（同窗口内编辑过的以内存为准，比库新）。
  // 顺带恢复该会话上次选的模型（config.model_id）；库里没记过 ⇒ 不动，沿用全局默认。
  async function ensureDraftLoaded(sid, projectId) {
    if (!sid || sid === DRAFT_SID) return
    draftProjectRef.current.set(sid, projectId ?? 0)
    if (draftsRef.current[sid]) return
    const res = await loadPersistedDraft(projectId ?? 0, sid)
    // 期间可能已切走 / 用户已开始输入 ⇒ 只在仍无本地草稿时回填（绝不覆盖新输入）。
    if (!res || draftsRef.current[sid]) return
    draftsRef.current = {
      ...draftsRef.current,
      [sid]: { text: res.text, attachments: res.attachments, images: res.images, pastes: res.pastes },
    }
    setDrafts(draftsRef.current)
    if (res.modelId) {
      setModelBySession((prev) => (prev[sid] !== undefined ? prev : { ...prev, [sid]: res.modelId }))
    }
  }

  return { ensureDraftLoaded }
}

function useDraftFlushOnHide(props, actions) {
  const { stateRef } = props
  const { flushDraftOf } = actions

  // 页面隐藏 / 卸载前把当前会话的草稿补落一次（防抖窗口内关窗不丢最后一次输入）。
  // best-effort：IPC 可能来不及回包，但绝大多数情况能落上。
  useEffect(() => {
    const flushActive = () => {
      const sid = stateRef.current.activeSessionId
      if (sid) flushDraftOf(sid)
    }
    const onHide = () => { if (document.visibilityState === 'hidden') flushActive() }
    window.addEventListener('beforeunload', flushActive)
    document.addEventListener('visibilitychange', onHide)
    return () => {
      window.removeEventListener('beforeunload', flushActive)
      document.removeEventListener('visibilitychange', onHide)
      flushActive()
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [])
}

export function useAppDrafts(props) {
  const actions = useDraftActions(props)
  const loader = useDraftLoader(props)
  useDraftFlushOnHide(props, actions)

  return {
    clearDraft: actions.clearDraft,
    ensureDraftLoaded: loader.ensureDraftLoaded,
    flushDraftOf: actions.flushDraftOf,
    patchDraft: actions.patchDraft,
  }
}