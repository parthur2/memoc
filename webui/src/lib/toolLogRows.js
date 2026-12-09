// toolLogRows.js —— 历史会话的工具行 → 前端 feed 行
// 🔴 旧版这里解析的是 "tool=xxx | desc=… | lines=±n" 这种自造文本格式，
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { fmtBytes, fmtDelta, fmtMs, toolGroup, truncate, fmtClock } from './logclassify'

// 路径归一（正斜杠 + 去 "./" 前缀 + 小写 —— Windows 路径大小写不敏感）。
function normPath(p) {
  let s = String(p || '').trim()
  if (!s) return ''
  s = s.replace(/\\/g, '/')
  while (s.startsWith('./')) s = s.slice(2)
  return s.toLowerCase()
}

// XML 属性取值：name="value"。
function attrOf(attrs, name) {
  const m = new RegExp(`${name}="([^"]*)"`).exec(attrs || '')
  return m ? m[1] : ''
}

// 变更清单 XML → { 归一路径: { added, removed } }。
// 形如：<filechange action="file_write" ok="true" addlines="3" removelines="1" …>./a.txt</filechange>
export function parseFileChanges(xml) {
  const map = {}
  const s = String(xml || '')
  const re = /<filechange\b([^>]*)>([^<]*)<\/filechange>/g
  let m
  while ((m = re.exec(s)) !== null) {
    const path = normPath(m[2] || '')
    if (!path) continue
    const added = Number(attrOf(m[1], 'addlines')) || 0
    const removed = Number(attrOf(m[1], 'removelines')) || 0
    if (!map[path]) map[path] = { added: 0, removed: 0 }
    map[path].added += added
    map[path].removed += removed
  }
  return map
}

// 一条工具日志 → 前端行模型（形状与实时行 toolToFeedRow 逐字段对齐）。
//   step 用「本行在列表里的序号」—— 历史行没有协议里的 step_id，用序号保证键唯一。
function toFeedRow(log, key, step) {
  const name = log.tool_name || '?'
  const ok = log.status !== 'error'
  // 卡头摘要 = **后端算好的工具主目标**（target：file_write 的 path / shell 的 cmd /
  // 调度工具的 title）—— 历史与实时同源，前端不再自己猜字段（早前只认 path/cmd ⇒ 调度工具没标题）。
  const target = String(log.target || '')
  const ch = parseFileChanges(log.file_changes)[normPath(target)] || { added: 0, removed: 0 }
  return {
    key,
    // 去重标签（与实时 tool 事件里同一个值）⇒ 实时行与历史行按标签配对去重。
    tag: String(log.tag || ''),
    group: toolGroup(name),
    name,
    icon: ok ? 'ok' : 'err',
    ok,
    running: false,
    round: Number(log.round) || 0,
    step,
    delta: fmtDelta(ch.added - ch.removed) || fmtBytes(0),
    plus: ch.added > 0 ? `+${ch.added}` : '',
    minus: ch.removed > 0 ? `−${ch.removed}` : '',
    summary: truncate(target || name, 60),
    target,
    ms: fmtMs(Number(log.tool_ms) || 0),
    out: log.content || '',
    // 失败原因：历史路径的真源 = toolcalls.errormsg（后端 SQL 已 SELECT 出来）。
    // 失败的工具常常 output 为空、原因只在 errormsg 里 ⇒ 没有它，展开后是一片空白。
    err: log.errormsg || '',
    params: log.tool_input ? [log.tool_input] : [],
    // 悬浮正文（协议口径的 note：调度工具 = 任务书 message）。
    note: String(log.note || ''),
    // 父子关联键：调度工具调用 → 它派生的子 Agent（后端按它归组）。
    toolcall_id: Number(log.toolcall_id) || 0,
    // 本工具会不会派生子 Agent（**后端出值**：工具自己在 ToolDef 里声明 spawns_subagent）。
    is_scheduler: log.is_scheduler === true,
  }
}

// 工具/日志行里只有 tool / mcp 两类型是工具行（think/content/other 不进 feed）。
function isToolRow(log) {
  return !!log && (log.log_type === 'tool' || log.log_type === 'mcp')
}

// logs（load_session_logs 回包，已按 ts_ms,id 升序）→ feed 行数组。
// key 用 `h<下标>`（history 前缀）：与实时 tool 行的 `t<round>-<step>-<name>` 不冲突。
// 🔴 有去重标签时 key 用 `h<标签>`：同一个调用 ⇒ 同一个 key（回灌两次也不换键）。
export function toolLogsToFeedRows(logs) {
  const rows = []
  const list = Array.isArray(logs) ? logs : []
  let step = 0
  for (let i = 0; i < list.length; i += 1) {
    const log = list[i]
    if (!isToolRow(log)) continue
    // 没有工具名 = 不是工具行（老数据），跳过
    if (!log.tool_name) continue
    const tag = String(log.tag || '')
    rows.push(toFeedRow(log, tag ? `h${tag}` : `h${i}`, step))
    step += 1
  }
  return rows
}

// 库里的日志行 → 「警告/错误」页签的行模型。
// 口径与 logclassify.js::alertLevel 对齐：error → err（红）；warn → warn（黄）。
// 每行给**标题 + 内容**两段：标题一行说清「是什么事」，内容是展开后看的细节。
export function toolLogsToAlertRows(logs) {
  // 数据真源 = **oplogs.logtype**（落库时写的就是级别：info/warn/error）+ toolcalls.status。
  const rows = []
  const list = Array.isArray(logs) ? logs : []
  for (let i = 0; i < list.length; i += 1) {
    const log = list[i]
    if (!log) continue
    const isTool = log.log_type === 'tool' || log.log_type === 'mcp'
    let level = null
    if (log.log_type === 'error') level = 'err'
    else if (log.log_type === 'warn') level = 'warn'
    else if (isTool && log.status === 'error') level = 'err'
    if (!level) continue
    const content = String(log.content || '')
    const title = isTool
      ? `${log.tool_name || '工具'} 失败`
      : truncate((content.split('\n')[0] || '日志'), 60)
    const detail = isTool
      ? (log.errormsg || content || '（无输出）')
      : content
    rows.push({
      key: `ha${i}`,
      level,
      at: fmtClock(Number(log.ts_ms) || 0),
      at_ms: Number(log.ts_ms) || 0,
      round: Number(log.round) || 0,
      title,
      text: detail,
    })
  }
  return rows
}
