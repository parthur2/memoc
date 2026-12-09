// logclassify.js —— 「一条记录该进哪一块」的唯一分类实现 + 展示口径的格式化。
// 🔴 与设计稿的一处措辞差异（已上报，未自行兜底）：设计稿写的是 `status=warn|error`，
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const LOG_TYPES = ['think', 'content', 'tool', 'mcp', 'other']
export const LOG_STATUSES = ['ok', 'error', 'aborted', 'truncated', 'loop', 'pending']

// ---------- 界面归属：右栏两块 + 不进右栏 ----------
export const BAND = {
  NONE: 'none',    // think | content | other(ok) —— 只进 Z3L 对话流 / Z2 日志页，不进右栏
  FEED: 'feed',    // tool | mcp           —— Z3R1 ToolFeed
  ALERT: 'alert',  // 任一异常 status       —— Z3R2 AlertLog
}

// ---------- 界面级别（对应 CSS .al-row.warn / .al-row.err）----------
export const LEVEL = { ERR: 'err', WARN: 'warn' }

// 异常 status → 界面级别。返回 null 表示「不是告警，不进 Z3R2」。
export function alertLevel(status) {
  if (status === 'error') return LEVEL.ERR
  if (status === 'aborted' || status === 'truncated' || status === 'loop') return LEVEL.WARN
  // ok / pending / 未知
  return null
}

// 一条工具/日志行（toolcalls / roundlist，或同形的内存记录）→ 进哪一块。
// 判定顺序即设计稿的优先级：异常优先于类型（一次失败的工具调用同时是 tool 又是 error，
// 按设计稿「status=warn|error → Z3R2」应落在告警块）。
export function classifyLog(row) {
  if (!row) return BAND.NONE
  if (alertLevel(row.status)) return BAND.ALERT
  if (row.log_type === 'tool' || row.log_type === 'mcp') return BAND.FEED
  return BAND.NONE
}

// think|content 是「对话流自身的内容」，不进右栏（设计稿原话）。
export function isConversational(logType) {
  return logType === 'think' || logType === 'content'
}

// ---------- 工具名 → 分组（真源 = 注册表里的实际工具名）----------
// 内置工具名唯一来源：src/agent/infra/tool/builtin/<工具名>/ 各自登记进注册表
//   file_write / file_read / file_edit / file_dir / file_delete / file_move / shell / sleep
// MCP 工具名唯一来源：src/agent/tools/mcp/tools.cpp defaultMCPTools()
//   list_directory / read_file
// 外部 MCP server 的工具名由 server 自己声明（mcp_client.h listTools()），不在上表 ⇒ 归 MCP 组。
const GROUP_OF = {
  file_read: '读取 / 检索',
  read_file: '读取 / 检索',
  list_directory: '读取 / 检索',
  file_dir: '读取 / 检索',
  file_write: '写入',
  file_edit: '写入',
  file_delete: '写入',
  file_move: '写入',
  shell: '执行',
  sleep: '等待',
}
export const MCP_GROUP = 'MCP'
export const GROUP_ORDER = ['读取 / 检索', '写入', '执行', '等待', MCP_GROUP]

export function toolGroup(action) {
  const a = String(action || '')
  if (a in GROUP_OF) return GROUP_OF[a]
  // 不在内置表里 ⇒ 来自 MCP server
  return MCP_GROUP
}

// ---------- 展示口径 ----------
// 设计稿 Z3R1「结果摘要（截断补 …）」；省略号用单字符 U+2026，与设计稿一致。
export function truncate(text, max = 60) {
  const s = String(text == null ? '' : text)
  if (s.length <= max) return s
  return s.slice(0, max) + '…'
}

// 工具卡的**卡头摘要**（唯一口径，实时路径与历史路径共用）。
// 🔴 早前这里显示的是协议字段 desc，而 desc 在 midware 端恒等于**工具名**
//   （见 src/midware/_util/uipc_emit.cpp 的 w.desc = action）⇒ 卡头显示成字面量 "file_write"。
export function toolHeadSummary(row, max = 60) {
  //   · 真源 = 工具的**主目标**（协议字段 target）：file_write/file_edit 的 path、shell 的 cmd；
  //   · 失败时优先显示失败原因（那才是用户要看的），完整原因仍在展开体里；
  //   · 超限按 max 字符截断（多出来的部分隐藏）—— 卡头是单行，CSS 再兜一层省略号。
  if (!row) return ''
  const err = row.err || ''
  const base = (!row.ok && err) ? err : (row.summary || row.target || '')
  return truncate(base, max)
}

// 耗时：<1s 用 ms，>=1s 用 s（设计稿里 12 ms / 6.2 s 两种形态）
export function fmtMs(ms) {
  const n = Number(ms)
  if (!Number.isFinite(n) || n <= 0) return ''
  if (n < 1000) return `${Math.round(n)} ms`
  return `${(n / 1000).toFixed(1)} s`
}

// 行数增量：dl>0 → '+n'，dl<0 → '−n'（U+2212 减号，与设计稿同形），0 → ''
export function fmtDelta(dl) {
  const n = Number(dl) || 0
  if (n === 0) return ''
  return n > 0 ? `+${n}` : `−${Math.abs(n)}`
}

// 字节增量：与行数同形，但带单位档
export function fmtBytes(db) {
  const n = Number(db) || 0
  if (n === 0) return ''
  const sign = n > 0 ? '+' : '−'
  const v = Math.abs(n)
  if (v < 1024) return `${sign}${v} B`
  return `${sign}${(v / 1024).toFixed(1)} KB`
}

// ts_ms / epoch ms → 设计稿的 H:MM:SS（日志页与告警行都用它）
export function fmtClock(ms) {
  const n = Number(ms)
  if (!Number.isFinite(n) || n <= 0) return ''
  const d = new Date(n)
  const p = (x) => String(x).padStart(2, '0')
  return `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`
}

// ts_ms → 设计稿的 H:MM:SS.mmm（Z2 日志页第一列是毫秒级）
export function fmtClockMs(ms) {
  const n = Number(ms)
  if (!Number.isFinite(n) || n <= 0) return ''
  const d = new Date(n)
  return `${fmtClock(n)}.${String(d.getMilliseconds()).padStart(3, '0')}`
}

// 大数缩写（22.5K / 1.2M）—— 只用于「字符数 / 步数」这类真实可数的量。
export function fmtCount(n) {
  const v = Number(n) || 0
  if (v < 1000) return String(v)
  if (v < 1000000) return `${(v / 1000).toFixed(1)}K`
  return `${(v / 1000000).toFixed(1)}M`
}

// ---------- 两个「记录 → 行模型」的构造（组件只负责画，判定都在这）----------

// uipc tool 事件 → Z3R1 .feed-row 模型
// 字段全部来自 ui_event.h：a/desc/target/ok/out/ms/dl/db/al/rm/p/i/r
export function toolToFeedRow(ev) {
  const ok = ev.ok !== false
  const dl = fmtDelta(ev.dl)
  const db = fmtBytes(ev.db)
  const round = Number(ev.r) || 0
  const step = Number(ev.i) || 0
  // ±行数用**独立的新增/删除计数**（al / rm），不用 dl：dl 是净值（加 3 删 1 ⇒ +2），
  // 拿它当「新增行数」会**少报甚至不报删除行** —— 工具卡的 ± chip 要求两个数各自为真。
  const al = Number(ev.al) || 0
  const rm = Number(ev.rm) || 0
  return {
    // 键含轮次+步号：同一次调用的「运行中」事件与「结果」事件键相同 ⇒ 前端按 key 覆盖，
    // 行数不翻倍，状态从「运行中」自然变成「完成 / 失败」。
    // 🔴 有去重标签时键改成 `t<标签>`：标签是**这次调用的唯一身份** ⇒ 实时行与库里的
    //    历史行能对上，合并时按标签去重 ⇒ 一次调用只出一张卡（老事件无标签 ⇒ 走旧键）。
    key: ev.tag ? `t${ev.tag}` : `t${round}-${step}-${ev.a || ''}`,
    // 去重标签（与 toolcalls.tag 同一个值；空 = 老事件没有标签）。
    tag: String(ev.tag || ''),
    group: toolGroup(ev.a),
    name: ev.a || '?',
    icon: ok ? 'ok' : 'err',
    ok,
    // run=1 表示这次调用**还在跑**（结果未出）。
    running: ev.run === true,
    round,
    step,
    // ±行数优先（file_* 有），没有行数增量时退到字节增量（设计稿 .fv 两种形态）
    delta: dl || db,
    plus: al > 0 ? `+${al}` : '',
    minus: rm > 0 ? `−${rm}` : '',
    // 结果摘要 = **工具主目标**（协议字段 target：file_write/file_edit 的 path、shell 的 cmd）。
    // 🔴 早前用的是 ev.desc，而 desc 在 midware 端恒等于**工具名**（uipc_emit.cpp: w.desc = action）
    //   ⇒ 卡头显示成字面量 "file_write" / "shell"（用户 2026-10-25 报障）。
    //   没有 target（老数据 / MCP 工具）才退到 desc。
    summary: truncate(ev.target || ev.desc || '', 60),
    target: ev.target || '',
    ms: fmtMs(ev.ms),
    out: ev.out || '',
    // 🔴 失败原因（协议字段 err）。失败的工具常常「没有输出但有原因」
    //   （例：file_edit 的 "old_string not found"）⇒ 没有它，UI 上只剩一个「失败」徽标。
    err: ev.err || '',
    // 入参（协议里的 p 数组，原样字符串）—— 工具卡展开时展示。
    params: Array.isArray(ev.p) ? ev.p : [],
    // 悬浮框正文（协议字段 note；调度工具 = 任务书 message）—— 鼠标悬停卡头摘要时显示。
    note: ev.note || '',
    // 本工具会不会派生子 Agent（协议字段 sched；**后端出值**：工具自己声明 spawns_subagent）。
    is_scheduler: ev.sched === true,
  }
}

// uipc log 事件 → Z3R2 .al-row 模型。/ 分类在这里，组件不再判。
// 注意：uipc 的 log 事件**没有** status 字段（ui_event.h encodeLog 只有 sid+text），
// 所以级别由调用方传入（runmodel.js 从文本前缀 / 来源推断后传，见该文件注释）。
export function logToAlertRow(text, level, atMs) {
  return {
    key: `a${atMs}-${String(text).slice(0, 24)}`,
    level: level === LEVEL.ERR ? LEVEL.ERR : LEVEL.WARN,
    at: fmtClock(atMs),
    text: String(text || ''),
  }
}
