// drafts.js —— Composer 草稿的「持久化侧」（每个会话一份：文本 / 附件 / 图片）
// 🔴 必须调 flushNow 的时机（否则写到错的会话上 / 丢最后一次输入）：
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md

import { loadSessionDraft, saveSessionDraft } from './projects/commands'

const SAVE_DEBOUNCE_MS = 800

// 待落库的内容与 timer（按 sid 各一份；内容来自调用方，模块不另存一份做真源）
const timers = new Map()     // sid -> timerId
const pending = new Map()    // sid -> { projectId, draft }

export function emptyDraft() {
  return { text: '', attachments: [], images: [], pastes: [] }
}

export function isDraftEmpty(d) {
  return !d || (!d.text && !(d.attachments || []).length && !(d.images || []).length &&
                !(d.pastes || []).length)
}

// 落库形状：File 对象丢掉，只留能跨进程的三个字段。
function wireAttachments(list) {
  return (list || []).map((a) => ({
    name: a.name || '',
    path: a.path || '',
    size: Number(a.size) || 0,
  }))
}

// 粘贴板 tab 的落库形状：kind/name/path/size/text 五个字段。
function wirePastes(list) {
  return (list || []).map((p) => ({
    kind: p.kind === 'img' ? 'img' : 'text',
    name: p.name || '',
    path: p.path || '',
    size: Number(p.size) || 0,
    text: p.text || '',
  }))
}

async function write(sid, projectId, draft) {
  try {
    await saveSessionDraft({ projectId, conversationId: sid, draft })
  } catch (e) {
    // 草稿是便利数据，写失败不打断任何主流程；但必须留痕（否则「切回来字没了」无从排查）。
    // eslint-disable-next-line no-console
    console.warn('[drafts] 保存草稿失败:', e?.message || e)
  }
}

// 防抖排队。同一个 sid 连续输入只保留最后一次内容。
export function schedulePersist(sid, projectId, draft) {
  if (!sid) return
  pending.set(sid, { projectId, draft })
  const t = timers.get(sid)
  if (t !== undefined) clearTimeout(t)
  timers.set(sid, setTimeout(() => {
    timers.delete(sid)
    const p = pending.get(sid)
    pending.delete(sid)
    if (p) write(sid, p.projectId, p.draft)
  }, SAVE_DEBOUNCE_MS))
}

// 立刻落库（切会话 / 发送成功 / 页面隐藏）。取消该 sid 的待发 timer，避免旧内容后到覆盖新内容。
export function flushNow(sid, projectId, draft) {
  if (!sid) return Promise.resolve()
  const t = timers.get(sid)
  if (t !== undefined) { clearTimeout(t); timers.delete(sid) }
  pending.delete(sid)
  return write(sid, projectId, draft)
}

// 读回一个会话的草稿 + 选中模型。库里没有 ⇒ 空草稿（新会话的常态，不是错误）。
// reason === 'not_found' ⇒ 会话在库里不存在（草稿会话 / 刚删除），返回 null 让调用方跳过。
export async function loadPersisted(projectId, conversationId) {
  try {
    const res = await loadSessionDraft({ projectId, conversationId })
    const attachments = (res.attachments || []).map((a, i) => ({
      id: `restored-${i}-${a.name || ''}`,
      name: a.name || '',
      path: a.path || '',
      size: Number(a.size) || 0,
      file: null,
      // 无路径 ⇒ 内容已不可能自动恢复（File 没了、也没路径可重读）。
      stale: !a.path,
    }))
    return {
      text: res.text || '',
      attachments,
      images: res.images || [],
      pastes: wirePastes(res.pastes),
      // 🔴 模型行主键 mid（整数；0 = 用全局默认）
      modelId: Number(res.model_id) || 0,
    }
  } catch (e) {
    // 会话不存在（草稿会话 / 已被删除）不是错误；其它失败也只降级成空草稿。
    if (e?.reason !== 'not_found') {
      // eslint-disable-next-line no-console
      console.warn('[drafts] 读取草稿失败:', e?.message || e)
    }
    return null
  }
}
