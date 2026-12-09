import { bridgeExec } from './bridge'

// 聊天框架的回复处理器（可插拔占位实现）。
// 后续接入真实后端 / Agent 时，替换本文件的 reply() 即可，无需改动 UI。

const HELP = `我是聊天框架的默认助手（占位实现）。
接入真实后端时，请替换 src/lib/chatAgent.js 里的 reply()。

内置命令：
· /exec node|python|powershell <代码> —— 经 cppBridge 执行脚本并返回输出
· /help —— 显示本帮助
支持语言：node / python / powershell`

export async function reply(text) {
  const t = (text || '').trim()
  if (!t) return '（空消息）'

  if (t === '/help' || t.toLowerCase() === 'help') return HELP

  if (t.startsWith('/exec')) {
    const rest = t.replace(/^\/exec\s*/, '')
    const lang = rest.split(/\s+/)[0]
    const code = rest.slice(lang.length).trim()
    if (!['node', 'python', 'powershell'].includes(lang)) {
      return '用法：/exec <node|python|powershell> <代码>'
    }
    if (!code) return '请提供要执行的代码，例如：/exec node console.log(1+2)'
    try {
      const res = await bridgeExec(lang, code)
      const out = (res.output || '').trim() || '(无输出)'
      return `[${lang}] 退出码 ${res.exitCode}\n\n${out}`
    } catch (e) {
      return `执行失败：${e.message}`
    }
  }

  return `（占位回复）你说的是："${t}"\n\n` + HELP
}
