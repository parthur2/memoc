// appMessages.js — App 的消息工厂 + 首屏欢迎语
// 单例生成器 nextMsgId()，保证全应用唯一（组件里不得自己造 id）。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { nextMsgId } from './sessions'

// 首屏默认会话的欢迎语 —— App 建壳时作为 initialMessage 塞进第一条 assistant 消息。
export const HELLO_MSG = '你好，我是 Agent Editor。输入指令或点下面的快捷入口开始。输入 /help 查看命令。'

const _now = () => new Date().toLocaleTimeString('zh-CN', { hour12: false })

export function userMsg(content) {
  return { id: nextMsgId(), role: 'user', content, time: _now() }
}

export function assistantMsg(content) {
  return { id: nextMsgId(), role: 'assistant', content, time: _now() }
}

// 库里的历史行（load_session_history 回包）→ App 的消息 shape（{id, role, content, time}）。
// dbId = messagelist.id（v1.15.8 向上翻页游标；实时消息没有 → 0）。
// reasoning = 后端还原的**逐轮思考**拼接（历史原本没有思考块；实时运行时是累加进同一条消息的）。
export function historyMsg(row) {
  // 库里 role 只有 user / assistant 两种；其余（system 等）一律按 assistant 渲染，不丢内容。
  // rounds = 逐执行轮拆分（round = **会话累计轮号**，与工具行 toolcalls.roundid 同源）——
  // 对话区按轮分段渲染用；后端没给（老数据/回退口径）时为空数组 ⇒ 前端按整条正文渲染（老行为）。
  // 每轮的 insert_msg = 该轮并入上下文的「插入」文本（会话级消息队列里的插入项；空串 = 本轮无插入）。
  return {
    id: nextMsgId(),
    dbId: Number(row.id) || 0,
    role: row.role === 'user' ? 'user' : 'assistant',
    content: row.text || '',
    reasoning: row.reasoning || '',
    rounds: (Array.isArray(row.rounds) ? row.rounds : []).map((r) => ({
      round: Number(r.round) || 0,
      text: r.text || '',
      reasoning: r.reasoning || '',
      // 该轮 token 用量明细 JSON 原文（轮次徽标算上下文占用）
      usage: r.usage || '',
      // 该轮并入上下文的插入文本（队列插入项；空串 = 本轮无插入）
      insertMsg: r.insert_msg || '',
    })),
    time: row.at_ms ? new Date(row.at_ms).toLocaleTimeString('zh-CN', { hour12: false }) : '',
  }
}
