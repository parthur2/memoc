import { bridgeExec, bridgeChatStart, extractDoneContent } from './bridge'

// 聊天框架的回复处理器（可插拔实现）。
// 接入真实后端 / Agent 时，替换本文件的 reply() 即可，无需改动 UI。
//
// 桥调用约定：
//   - reply(text, sessionId) —— 多收一个 sessionId，所有 cppBridge 调用都强制传第 5 个参数。
//   - /exec 走 bridgeExec（保持兼容；内部也按 sessionId 路由）。
//
// 两段式收口：
//   - 普通消息走 bridgeChatStart 两段式收口：started 确认（5s 短超时）后等 uipc finish 事件，
//     resolve 于 finish 事件。
//   - 返回值统一带 kind：'local'（本地命令直接可渲染）/ 'done'（finish 内容落消息）/
//     'error'（桥失败；若有流式内容，App 侧会拼接展示）。
//   - 流式 content 不经这里 —— App.jsx 直接订阅 onChatEvent 增量渲染。

const HELP = `我是聊天框架的默认助手（占位实现）。
接入真实后端时，请替换 src/lib/chatAgent.js 里的 reply()。

内置命令：
· /exec node|python|powershell <代码> —— 经 cppBridge 执行脚本并返回输出
· /help —— 显示本帮助
支持语言：node / python / powershell`

// 从 done 事件里取最终内容 —— 复用 bridge 的 extractDoneContent（口径统一）。

export async function reply(text, sessionId, opts = {}) {
  const t = (text || '').trim()
  if (!t) return { sessionId, content: '（空消息）', kind: 'local' }

  if (!sessionId) {
    return { sessionId: '', content: '（错误：reply() 缺少 sessionId；请先创建会话）', kind: 'local' }
  }

  if (t === '/help' || t.toLowerCase() === 'help') {
    return { sessionId, content: HELP, kind: 'local' }
  }

  if (t.startsWith('/exec')) {
    const rest = t.replace(/^\/exec\s*/, '')
    const lang = rest.split(/\s+/)[0]
    const code = rest.slice(lang.length).trim()
    if (!['node', 'python', 'powershell'].includes(lang)) {
      return { sessionId, content: '用法：/exec <node|python|powershell> <代码>', kind: 'local' }
    }
    if (!code) return { sessionId, content: '请提供要执行的代码，例如：/exec node console.log(1+2)', kind: 'local' }
    try {
      // bridgeExec(lang, code, sessionId) —— 第 3 个参数就是 sessionId
      const res = await bridgeExec(lang, code, sessionId)
      const out = (res.output || '').trim() || '(无输出)'
      return { sessionId, content: `[${lang}] 退出码 ${res.exitCode}\n\n${out}`, kind: 'local' }
    } catch (e) {
      return { sessionId, content: `执行失败：${e.message}`, kind: 'local' }
    }
  }

  // 普通消息：两段式收口 —— started 确认后等 done，把 done 的最终内容交回
  // sendMessage 收口。流式 token 已由 App.jsx 的 onChatEvent 订阅直接写入占位消息。
  // opts.modelId（可选）= Z5 模型下拉选中的模型标识，透传给 chat_start 第 3 参；
  // opts.images（可选）= vision 图片绝对路径数组，同样透传第 3 参（见 bridge.js chatStartExtra）。
  try {
    const done = await bridgeChatStart(t, sessionId, opts)
    return { sessionId, content: extractDoneContent(done), kind: 'done' }
  } catch (e) {
    return { sessionId, content: `chat_start 失败：${e.message}`, kind: 'error' }
  }
}
