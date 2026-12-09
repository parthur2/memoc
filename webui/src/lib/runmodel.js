// runmodel.js —— 把 uipc 事件流（src/uipc/ui_event.h）折成「本次运行」的模型。
// 🔴 2026-10-23：Z2 去掉「TODO / 变更」两页 ⇒ 只服务那两页的 plan 事件聚合、files 聚合、
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import {
  BAND, LEVEL, classifyLog, toolToFeedRow, toolGroup,
  truncate, fmtClock, fmtClockMs,
} from './logclassify'
import { mergeLogRows, DB_LOG_MAX } from './logRows'
import { attachLive } from './logTree'
import { mergeSubAgentEvent, toolKeyOf } from './subAgents'
// 🔴 「历史会话回灌」整段已拆到 runmodel_hydrate.js（runmodel.js 顶破 30KB 红线后按业务拆）。
import {
  applyHydrateAction, applyHydrateFeed, applyHydrateLogPage, applyRestoreRun, mergeHydrateRows,
} from './runmodel_hydrate'

// 单会话最多保留的条目数（防止长跑会话把内存吃穿；超出丢最旧）
const CAP = { feed: 300, alerts: 200, logs: 800, dbLogs: DB_LOG_MAX }

// 运行态的初始模型（轮次面 / 运行态 / 可观测量）。
// 字段口径与旧版 initialRunModel 一一对应（只是拆成三段，避免单个函数超 50 行）。
function runFace(sid) {
  return {
    sid,
    // 轮次面（round / req 事件）
    round: 0, maxRounds: 0, phase: '', reqCount: 0,
    model: '', url: '',
    // 运行态（round:begin → 运行中；finish / idle → 待命）
    active: false, finished: false, ok: true, cancelled: false, exitCode: null,
    startedAtMs: 0, endedAtMs: 0,
    // 量（真实可数的：正文字符数、步数、条数）
    chars: 0,
    inTokens: '',
    resultSummary: '',
    tps: 0,
  }
}

// 会话元信息面的初始模型（模式 / 进度 / 提醒 / 元信息 / 压缩 / 任务步骤）。
// 设计稿 §6 的 4 种「带 sid 的」信息都在这里；schema 不带 sid 的在 App 侧消费。
function runMetaFace() {
  return {
    mode: '', progress: null, attention: null, meta: null,
    // compress —— 内部机制（上下文压缩）进行中：state=start 起、state=end 落。
    compressing: false, compressLabel: '',
    // LLM 自报的步骤清单（`<section tp=tasksteps>` 原文）—— 「任务步骤」面板的唯一数据源。
    tasksteps: '',
  }
}

// 集合与内部状态的初始模型（行集合 / 逐行 diff / 子 Agent 流 / 展开全部开关）。
function runCollections() {
  return {
    // 集合（顺序即到达顺序，渲染不再排序）
    feed: [], alerts: [], trace: [], logs: [],
    // 日志页的**库内历史行**（load_session_logs 回包 ⇒ lib/logRows.js 归一化后的行模型）。
    dbLogs: [],
    // 日志页的**层级树**（load_session_tree 回包 ⇒ lib/logTree.js 归一化后的消息/轮次/明细）。
    dbTree: null,
    // 逐行 diff（按「轮次+步号」索引）：工具卡用它画逐行增删（键 = `${round}-${step}`）。
    stepDiffs: {},
    // 子 Agent 的实时流（subagent 事件）：{ [subid]: { subid, title, status, toolKey, rounds } }。
    subAgents: {},
    // 「展开全部」：会话级开关（工具卡全展开 + 子 Agent 即时内容跟着流）。
    expandAll: false,
    // paths 事件
    logDir: '', sessionDb: '',
    // 轮内文本累计（不是最终态，flush 后进 logs）
    _roundText: { think: '', content: '' },
    _lastErr: '',
    // 历史工具行的**挂起缓冲**（hydrateFeed 用）：{ sid, rows }。
    _hydrate: null,
  }
}

// 本轮最终结果摘要（<resultsummary> 块正文；空 = 模型没给）
// content 事件带的 LLM 流式速率（token/s；0 = 未知）
export function initialRunModel(sid) {
  return {
    ...runFace(sid),
    ...runMetaFace(),
    ...runCollections(),
  }
}

function push(capped, arr, item) {
  const out = arr.length >= capped ? arr.slice(arr.length - capped + 1) : arr.slice()
  out.push(item)
  return out
}

// 同 key 的行**替换**而不是追加。
// 一次工具调用会先发「运行中」事件、结果到达后再发一条同 (round,step) 的结果事件
// ⇒ 按 key 覆盖：行数不翻倍，状态从「运行中」自然变成「完成 / 失败」。
function upsert(capped, arr, item) {
  const i = arr.findIndex((r) => r && r.key === item.key)
  if (i < 0) return push(capped, arr, item)
  const out = arr.slice()
  out[i] = { ...out[i], ...item }
  return out
}

// stepDiffs 的条数上限（超了丢最旧的；对象键序 = 插入序）。
const CAP_STEP_DIFFS = 200
function capStepDiffs(map) {
  const keys = Object.keys(map)
  if (keys.length <= CAP_STEP_DIFFS) return map
  const out = {}
  for (const k of keys.slice(keys.length - CAP_STEP_DIFFS)) out[k] = map[k]
  return out
}

// ---------- 各事件的折叠函数（每个都很小，便于单测）----------

function applyRound(s, ev) {
  const r = Number(ev.r) || s.round
  if (ev.phase === 'begin') {
    // 新一轮：上一轮的 think/content 落到日志页（与 roundlist 一行一轮的口径一致）
    s = flushRoundText(s)
    s.round = r
    s.maxRounds = Number(ev.max) || s.maxRounds
    s.phase = 'begin'
    s.active = true
    if (!s.startedAtMs) s.startedAtMs = Date.now()
  } else {
    s.phase = ev.phase || 'end'
    s.round = r || s.round
  }
  return s
}

function applyReq(s, ev) {
  return {
    ...s,
    reqCount: s.reqCount + 1,
    model: ev.model || s.model,
    url: ev.url || s.url,
    round: Number(ev.r) || s.round,
  }
}

// diff 事件（D35）：一次工具调用产生的**逐行**变更（与 tool 事件并行发：tool 在前、本条在后）。
// 键 = 「轮次+步号」⇒ 工具卡（ToolCard）按这个键取自己的逐行块。
// shape 先归一化（normHunks）：坏数据跳过、绝不 throw（与 C++ 侧 parseEvent 同口径）。
function normHunks(raw) {
  if (!Array.isArray(raw)) return []
  const out = []
  for (const h of raw) {
    if (!h || typeof h !== 'object') continue
    const lines = []
    if (Array.isArray(h.l)) {
      for (const d of h.l) {
        if (!d || typeof d !== 'object') continue
        const k = typeof d.k === 'string' ? (d.k.charAt(0) || ' ') : ' '
        lines.push({ k, o: Number(d.o) || 0, n: Number(d.n) || 0, text: String(d.t == null ? '' : d.t) })
      }
    }
    out.push({ os: Number(h.os) || 0, ns: Number(h.ns) || 0, lines })
  }
  return out
}

function applyDiff(s, ev) {
  const file = ev.file || ''
  const hunks = normHunks(ev.hunks)
  if (!file || !hunks.length) return s
  const truncated = ev.trunc === true
  // 按「轮次+步号」存一份（工具卡按这个键取自己的逐行块）。
  const stepKey = `${Number(ev.r) || 0}-${Number(ev.i) || 0}`
  const prevStep = s.stepDiffs[stepKey]
  const stepDiffs = capStepDiffs({
    ...s.stepDiffs,
    [stepKey]: {
      file,
      hunks: prevStep ? prevStep.hunks.concat(hunks) : hunks,
      truncated: (prevStep ? prevStep.truncated : false) || truncated,
    },
  })
  return { ...s, stepDiffs }
}

// tool 事件 = 一次已完成的工具调用（= 一个 Step 落地）
function applyTool(s, ev) {
  const row = toolToFeedRow(ev)
  const next = {
    ...s,
    round: Number(ev.r) || s.round,
    feed: upsert(CAP.feed, s.feed, row),
    trace: upsert(CAP.feed, s.trace, {
      key: row.key, name: row.name, ok: row.ok, ms: row.ms, round: Number(ev.r) || 0,
      // out 只留失败原因（人读的），不存完整输出（避免长跑会话把内存吃穿）
      out: row.ok ? '' : String(ev.out || '').slice(0, 200),
    }),
    logs: upsert(CAP.logs, s.logs, {
      key: `l${row.key}`,
      ts: Date.now(), round: Number(ev.r) || 0,
      log_type: toolGroup(ev.a) === 'MCP' ? 'mcp' : 'tool',
      status: row.ok ? 'ok' : 'error',
      content: `${row.name}${row.summary ? ' · ' + row.summary : ''}`,
      // 工具名 / 目标：与库内历史行配对去重要用（同一个调用在两边各有一份）。
      name: row.name, target: row.target,
      ms: ev.ms, bytes: Number(ev.db) || 0,
    }),
  }
  // 失败的调用同时进 Z3R2（级别 err）——与设计稿「工具失败 → 告警块」一致
  if (!row.ok) {
    next.alerts = push(CAP.alerts, next.alerts, {
      key: `a${row.key}`, level: LEVEL.ERR, at: fmtClock(Date.now()),
      title: `${row.name} 失败`,
      // 🔴 失败原因优先取 err（协议里独立于 out 的失败原因字段），
      //   没有才退到 out / 摘要 —— 旧口径只取 out，而失败的工具常常 out 为空
      //   ⇒ 告警行显示成「xxx 失败：无输出」，等于没告诉用户出了什么事。
      text: `${row.name} 失败：${truncate(row.err || ev.out || row.summary || '无输出', 120)}`,
      heuristic: false,
    })
  }
  return next
}

// subagent 事件 = 子 Agent 的实时流（正文/思考/工具/轮次）⇒ 归到那张调度工具卡。
function applySubAgent(s, ev) {
  const subid = Number(ev.sub) || 0
  if (!subid) return s
  const key = toolKeyOf(s.feed, Number(ev.r) || 0, Number(ev.i) || 0)
  const prev = s.subAgents[subid]
  const merged = mergeSubAgentEvent(prev, ev)
  const withKey = key ? { ...merged, toolKey: key } : merged
  return { ...s, subAgents: { ...s.subAgents, [subid]: withKey } }
}

// log 文本的级别启发式 —— **只在事件没带 level 时**的回退路径（见文件头 ②）。
// wire 上有 level（kFLevel）时一律用真值，不再猜。
const ERR_HINT = /(^|\W)(error|failed|失败|异常|fatal|panic|exception)(\W|$)/i
const WARN_HINT = /(^|\W)(warn|guard|loop|truncat|abort|折叠|超时|timeout|重试|纠偏|守卫)(\W|$)/i

export function levelFromLogText(text) {
  const t = String(text || '')
  if (ERR_HINT.test(t)) return LEVEL.ERR
  if (WARN_HINT.test(t)) return LEVEL.WARN
  // 普通诊断行 → 不进 Z3R2
  return null
}

// 事件里的 level（发射侧真值，planner_sink 从 IPlannerObserver::onLogLine 原样透传）
// → 本模型的 LEVEL 枚举。空串 / 未识别的值 → null = 「未分级」，交给回退路径。
function levelFromWire(raw) {
  const v = String(raw || '').toLowerCase()
  if (v === 'error' || v === 'err' || v === 'fatal') return LEVEL.ERR
  if (v === 'warn' || v === 'warning') return LEVEL.WARN
  return null
}

function applyLog(s, ev) {
  const text = String(ev.text || '')
  // 优先用发射侧真值；只有事件没带 level 时才回退文本启发式，并标 heuristic:true。
  // heuristic 标记是给排查用的 —— 它表示「这条级别是猜的」，不是数据的一部分。
  let level = levelFromWire(ev.level)
  let heuristic = false
  if (!level) { level = levelFromLogText(text); heuristic = !!level }
  // 判定走 logclassify（唯一分类实现）：log_type=other 且非异常 → BAND.NONE
  const band = classifyLog({ log_type: 'other', status: level === LEVEL.ERR ? 'error' : level ? 'loop' : 'ok' })
  const next = {
    ...s,
    logs: push(CAP.logs, s.logs, {
      key: `l${Date.now()}-${text.slice(0, 20)}`,
      ts: Date.now(), round: s.round, log_type: 'other',
      status: level === LEVEL.ERR ? 'error' : level ? 'loop' : 'ok',
      content: text, ms: 0, bytes: 0,
    }),
  }
  if (band === BAND.ALERT) {
    next.alerts = push(CAP.alerts, next.alerts, {
      key: `a${Date.now()}-${text.slice(0, 20)}`, level, at: fmtClock(Date.now()),
      title: truncate(text.split('\n')[0] || '日志', 60),
      text: truncate(text, 200), heuristic,
    })
  }
  return next
}

// tasksteps 事件（v1.15.0）：LLM 输出的**最新一份** `<section tp=tasksteps>` 原文。
// **覆盖写**（每轮新块赢，与后端 messagelist.tasksteps 的覆盖语义一致）。
function applyTaskSteps(s, ev) {
  const raw = typeof ev.tasksteps === 'string' ? ev.tasksteps : ''
  // 空串不覆盖（避免把已有步骤擦掉）
  if (!raw) return s
  return { ...s, tasksteps: raw }
}

function applyThinking(s, ev, kind) {
  const buf = { ...s._roundText }
  buf[kind] = (buf[kind] || '') + String(ev.text || '')
  // tps 只挂在 content 上（reasoning 的 SSE 分片不带速率）；无真值则沿用上一个已知值。
  const tps = kind === 'content' && Number(ev.tps) > 0 ? Number(ev.tps) : s.tps
  return {
    ...s,
    chars: kind === 'content' ? s.chars + String(ev.text || '').length : s.chars,
    round: Number(ev.r) || s.round,
    active: true,
    tps,
    _roundText: buf,
  }
}

// 轮内累计文本 → 一条日志（对应 roundlist 里 think|content 列的行）
function flushRoundText(s) {
  const { think, content } = s._roundText || {}
  let logs = s.logs
  if (think) {
    logs = push(CAP.logs, logs, {
      key: `lthink${s.round}-${Date.now()}`, ts: Date.now(), round: s.round,
      log_type: 'think', status: 'ok', content: truncate(think, 2000), ms: 0, bytes: 0,
    })
  }
  if (content) {
    logs = push(CAP.logs, logs, {
      key: `lcontent${s.round}-${Date.now()}`, ts: Date.now(), round: s.round,
      log_type: 'content', status: 'ok', content: truncate(content, 2000), ms: 0, bytes: 0,
    })
  }
  return { ...s, logs, _roundText: { think: '', content: '' } }
}

function applyFinish(s, ev) {
  const ok = ev.ok !== false
  // cancelled 的判据与 App.jsx 收口一致：ok=false 且没有 error 事件（chat_assemble 会先补 error）
  const cancelled = !ok && !s._lastErr
  const next = {
    ...flushRoundText(s),
    finished: true, active: false, ok, cancelled,
    // 收口时清掉「正在压缩上下文」提示（压缩途中崩了也不会卡住不消失）。
    compressing: false, compressLabel: '',
    exitCode: typeof ev.exit === 'number' ? ev.exit : s.exitCode,
    endedAtMs: Date.now(),
    // resultsummary 是**本轮最终结果摘要文本**（agent yaml 的 resultsummary 开关打开后
    // 由 <resultsummary> 块给出），不是 token 数 —— 不能写进 inTokens。
    resultSummary: ev.resultsummary || s.resultSummary || '',
    inTokens: s.inTokens,
  }
  if (!ok) {
    next.alerts = push(CAP.alerts, next.alerts, {
      key: `afinish${Date.now()}`, level: LEVEL.ERR, at: fmtClock(Date.now()),
      text: `本轮失败退出（exit=${next.exitCode ?? '?'}）${ev.resultsummary ? '：' + truncate(ev.resultsummary, 160) : ''}`,
      heuristic: false,
    })
  }
  return next
}

function applyError(s, ev) {
  const text = truncate(ev.text || '子进程错误', 200)
  return {
    ...s,
    _lastErr: text,
    alerts: push(CAP.alerts, s.alerts, {
      key: `aerr${Date.now()}`, level: LEVEL.ERR, at: fmtClock(Date.now()), text, heuristic: false,
    }),
    logs: push(CAP.logs, s.logs, {
      key: `lerr${Date.now()}`, ts: Date.now(), round: s.round, log_type: 'other',
      status: 'error', content: text, ms: 0, bytes: 0,
    }),
  }
}

// ---------- 设计稿 §6 余下 4 种带 sid 的事件 ----------

// progress：长任务进度。🔴 total==0 表示**不确定进度**（只知道在忙）—— 原样存 {label,cur,total}，
//   由消费方（StatusBar）决定怎么渲染；**绝不**在这里做 cur/total 除法（分母可能是 0）。
function applyProgress(s, ev) {
  return {
    ...s,
    progress: {
      label: String(ev.label || ''),
      cur: Number(ev.cur) || 0,
      // 0 = 不确定
      total: Number(ev.total) || 0,
    },
  }
}

// mode：当前模式变更。空串 = 回到「无模式」（普通对话），消费方按缺省渲染。
function applyMode(s, ev) {
  return { ...s, mode: String(ev.mode || '') }
}

// compress：内部机制（上下文压缩）进行中。state=start ⇒ compressing=true；state=end ⇒ 落回 false。
// 压缩失败也会发 end ⇒ 提示不会卡住不消失。
function applyCompress(s, ev) {
  const starting = String(ev.state || '') === 'start'
  return {
    ...s,
    compressing: starting,
    compressLabel: starting ? (String(ev.label || '') || '正在压缩上下文') : '',
  }
}

// attention：需要提醒用户（done | question | error）。与 error 事件的区别见 ui_event.h ——
//   它不改变会话状态，只驱动提示；这里只记录最近一条，提示副作用由 App 的进程级订阅做。
function applyAttention(s, ev) {
  return {
    ...s,
    attention: {
      kind: String(ev.kind || ''),
      sound: ev.sound === true,
      at: Date.now(),
    },
  }
}

// session_meta：会话元信息（标题 / 消息数 / 最后更新 epoch 秒）。
function applySessionMeta(s, ev) {
  return {
    ...s,
    meta: {
      title: String(ev.title || ''),
      msgs: Number(ev.msgs) || 0,
      upd: Number(ev.upd) || 0,
    },
  }
}

// ---------- 历史会话的工具行回灌（hydrateFeed）----------
// 🔴 这一整段已拆到 runmodel_hydrate.js（runmodel.js 顶破 30KB 红线后按业务拆）；
//    这里是「实时事件折叠」与「历史回灌」的唯一接缝。

function applyResetAction(state, action) {
  const fresh = initialRunModel(action.sid ?? state.sid)
  // reset 前到达的回灌（见 applyHydrateAction 的挂起分支）→ 这一刻正是灌入时机
  const h = state._hydrate
  if (h && h.sid === fresh.sid) return applyHydrateFeed(fresh, h.rows)
  return fresh
}

// ---------- 主 reducer ----------
// action: { type:'reset' } | { type:'ev', ev } | { type:'hydrateFeed', sid, rows }
//        | { type:'hydrateLogPage', sid, rows } | { type:'restoreRun', sid, run }
export function runReducer(state, action) {
  if (action.type === 'reset') return applyResetAction(state, action)
  if (action.type === 'hydrateFeed') return applyHydrateAction(state, action)
  if (action.type === 'restoreRun') {
    // 运行态恢复（切回对账）：还没 reset 到该 sid ⇒ 挂到 _hydrate（reset 时应用）；
    //   已经切走 ⇒ 丢弃（下次切回会重新对账）。
    if (action.sid && action.sid !== state.sid) {
      const prev = (state._hydrate && state._hydrate.sid === action.sid) ? state._hydrate.rows : null
      return { ...state, _hydrate: { sid: action.sid, rows: mergeHydrateRows(prev, { run: action.run }) } }
    }
    return applyRestoreRun(state, action.run)
  }
  if (action.type === 'hydrateLogPage') {
    // 会话已切走 ⇒ 直接丢弃（日志页数据没有「跨会话暂存」的需求）。
    if (action.sid && action.sid !== state.sid) return state
    return applyHydrateLogPage(state, action.rows || {})
  }
  if (action.type !== 'ev') return state
  const ev = action.ev
  if (!ev || !ev.t) return state
  switch (ev.t) {
    case 'round':     return applyRound(state, ev)
    case 'req':       return applyReq(state, ev)
    case 'tool':      return applyTool(state, ev)
    case 'subagent':  return applySubAgent(state, ev)
    case 'diff':      return applyDiff(state, ev)
    case 'log':       return applyLog(state, ev)
    case 'tasksteps': return applyTaskSteps(state, ev)
    case 'reasoning': return applyThinking(state, ev, 'think')
    case 'content':   return applyThinking(state, ev, 'content')
    case 'finish':    return applyFinish(state, ev)
    case 'error':     return applyError(state, ev)
    // 设计稿 §6 余下 4 种（带 sid 的）。schema 不带 sid ⇒ 进程级，在 App 侧消费，不在此处。
    case 'progress':     return applyProgress(state, ev)
    case 'mode':         return applyMode(state, ev)
    case 'attention':    return applyAttention(state, ev)
    case 'compress':     return applyCompress(state, ev)
    case 'session_meta': return applySessionMeta(state, ev)
    case 'idle':      return { ...state, active: false, compressing: false, compressLabel: '' }
    case 'paths':     return { ...state, logDir: ev.log_dir || state.logDir, sessionDb: ev.session_db || state.sessionDb }
    // user：桌面端在 sendMessage 里已本地回显（App.jsx appendMessage），
    // 再收这条会**双份**。这条事件是给 TUI（无本地回显）用的，此处刻意忽略。
    case 'user':      return state
    default:          return state
  }
}

// ---------- 派生量（组件只调这些，不再自己统计）----------
// 日志页的行 = 库内历史行 + 进程内实时行（同一件事两边各一份 ⇒ 按业务键配对去重）。
export function logRows(m) {
  return mergeLogRows(m.dbLogs, m.logs)
}

// 日志页的层级树 = 库内消息/轮次/明细 + 进程内实时行归位（lib/logTree.js）。
export function logTreeOf(m) {
  return attachLive(m.dbTree, m.logs)
}

// tools = 已完成的工具调用数；每个工具调用就是「一步」⇒ 状态栏/底栏的「N 步」用它。
export function modelCounts(m) {
  const errs = m.alerts.filter((a) => a.level === LEVEL.ERR).length
  return {
    tools: m.feed.length,
    logs: m.logs.length,
    alerts: m.alerts.length,
    errs,
    warns: m.alerts.length - errs,
  }
}

// feed 按组切分，保持 GROUP_ORDER 的顺序（设计稿 .rg 分组小标题）
export function groupFeed(feed) {
  const map = new Map()
  for (const r of feed) {
    if (!map.has(r.group)) map.set(r.group, [])
    map.get(r.group).push(r)
  }
  return [...map.entries()].map(([name, rows]) => ({ name, rows }))
}

// 运行中的耗时（没有 end 就用 now）
export function elapsedMs(m, nowMs = Date.now()) {
  if (!m.startedAtMs) return 0
  return (m.endedAtMs || nowMs) - m.startedAtMs
}

export { fmtClockMs }

// ==================== per-sid 多实例层（切会话不丢数据）====================
// 单模型版 sid 一变就整体 reset ⇒ A 正在跑时切到 B，A 的工具卡/轮号/计时全丢。本层按 sid 存多份模型、
// 事件按 sid 路由 ⇒ 切走只是「换一个看」；折叠逻辑仍复用 runReducer（既有契约，两个 e2e 锁死）。
export function initialRunModels() {
  return { bySid: {} }
}

// 某个 sid 的模型：没有就建初始态的（**已存在的一律原样返回，绝不重置**）。
function modelOf(bySid, sid) {
  return bySid[sid] || initialRunModel(sid)
}

// 把一条动作落到某个 sid 的模型上：复用 runReducer，算完写回 bySid。
function applyToModel(state, bySid, sid, inner) {
  const existed = !!bySid[sid]
  const cur = modelOf(bySid, sid)
  const next = runReducer(cur, inner)
  // 没变化就不动 state；但**新建的模型必须落表**（否则这个 sid 进不了订阅表）。
  if (next === cur && existed) return state
  return { ...state, bySid: { ...bySid, [sid]: next } }
}

// per-sid 主 reducer：按 action.sid 路由。动作：ensure（建模型，不重置）/ ev / hydrateFeed
// / hydrateLogPage / restoreRun / drop（会话没了）。⚠ 没有 reset —— 切走不重置正是本次重构的核心。
export function modelsReducer(state, action) {
  if (!action) return state
  const bySid = (state && state.bySid) || {}
  const sid = action.sid
  if (action.type === 'drop') {
    if (!sid || !bySid[sid]) return state
    const next = { ...bySid }
    delete next[sid]
    return { ...state, bySid: next }
  }
  if (!sid) return state
  if (action.type === 'ensure') {
    if (bySid[sid]) return state
    return { ...state, bySid: { ...bySid, [sid]: initialRunModel(sid) } }
  }
  switch (action.type) {
    case 'ev': return applyToModel(state, bySid, sid, { type: 'ev', ev: action.ev })
    case 'hydrateFeed': return applyToModel(state, bySid, sid, { type: 'hydrateFeed', sid, rows: action.rows })
    case 'hydrateLogPage': return applyToModel(state, bySid, sid, { type: 'hydrateLogPage', sid, rows: action.rows })
    case 'restoreRun': return applyToModel(state, bySid, sid, { type: 'restoreRun', sid, run: action.run })
    case 'expandAll': {
      const cur = modelOf(bySid, sid)
      if (cur.expandAll === !!action.value) return state
      return { ...state, bySid: { ...bySid, [sid]: { ...cur, expandAll: !!action.value } } }
    }
    default: return state
  }
}
