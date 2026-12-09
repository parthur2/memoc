// streamBuffer.js — 流式落字的合帧缓冲
// 🔴 合帧必须**按轮**分：正文按执行轮分段渲染（对话区「每个 round 一个段落」），
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export function queueDelta(streams, sid, delta, dispatch, round) {
  const st = streams.get(sid)
  if (!st || !delta) return
  const r = Number(round) || 0
  // 轮号变了 ⇒ 先把上一轮攒着的增量发出去（别把两轮的正文并成一段）
  if (st.buf && (Number(st.bufRound) || 0) !== r) {
    const d = st.buf
    st.buf = ''
    st.acc += d
    dispatch({ type: 'appendDelta', sid, messageId: st.messageId, delta: d, round: st.bufRound })
  }
  st.bufRound = r
  st.buf += delta
  if (st.rafId) return
  st.rafId = requestAnimationFrame(() => {
    st.rafId = 0
    if (st.buf) {
      const d = st.buf
      st.buf = ''
      st.acc += d
      dispatch({ type: 'appendDelta', sid, messageId: st.messageId, delta: d, round: st.bufRound })
    }
  })
}

// 收口流式消息：flush 余量 → 与最终内容对账
//   该分支**不能**清空轮块（清空 ⇒ 工具卡失去归属 ⇒ 全被当成孤儿卡），
//   只把末轮正文换成后端的权威值（与历史回放 / 落库口径一致）。
export function closeStream(streams, sid, finalContent, dispatch, clearPollTimer) {
  if (clearPollTimer) clearPollTimer(sid)
  const st = streams.get(sid)
  if (!st) return ''
  if (st.rafId) { cancelAnimationFrame(st.rafId); st.rafId = 0 }
  streams.delete(sid)
  if (st.buf) {
    const d = st.buf
    st.buf = ''
    st.acc += d
    dispatch({ type: 'appendDelta', sid, messageId: st.messageId, delta: d, round: st.bufRound })
  }
  if (typeof finalContent === 'string' && finalContent && finalContent !== st.acc) {
    if (finalContent.startsWith(st.acc)) {
      const tail = finalContent.slice(st.acc.length)
      st.acc = finalContent
      // 尾巴没有轮号 ⇒ 不传 round（reducer 并入最后一块）。
      dispatch({ type: 'appendDelta', sid, messageId: st.messageId, delta: tail })
    } else {
      st.acc = finalContent
      dispatch({ type: 'settleMessage', sid, messageId: st.messageId, content: finalContent })
    }
  }
  return st.acc
}

// 读取某条流式消息的已流出累计（closeStream 前取）。
export function streamAcc(streams, sid) {
  return streams.get(sid)?.acc ?? ''
}
