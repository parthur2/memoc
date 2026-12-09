// selftest-logrdb.mjs —— Z2「日志」页接数据库的行模型自检（归一化 + 历史/实时合并去重）
//
// 覆盖：
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const { dbLogsToLogRows, mergeLogRows, logRowKey, DB_LOG_TYPES, DB_LOG_MAX } =
  await import('./src/lib/logRows.js')
const { initialRunModel, runReducer, logRows, logTreeOf } = await import('./src/lib/runmodel.js')
const { normalizeTree, attachLive, groupTools, sessionLimitOf, roundCtx, ctxLevel, ctxText,
        filterTree, treeStats, compressLabel } = await import('./src/lib/logTree.js')

let passed = 0
let failed = 0

function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) {
    passed++
    console.log(`PASS  ${name}`)
  } else {
    failed++
    console.log(`FAIL  ${name}  ⇒ 实际 ${a} / 期望 ${e}`)
  }
}
function checkTrue(name, actual) { check(name, !!actual, true) }

// 定位 webui 根：bundle 落在 webui/tmp/（→ 上级），或运行时 cwd 就是 webui。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'pages', 'LogTree.jsx'))) return c
  }
  return path.resolve(here, '..')
}
function readSrc(rel) {
  return fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
}

// ---- 库里的真实行形状（load_session_logs 回包）----
// 🔴 target 是**后端按工具声明的 target_path 从入参算好后回传的**（toolTargetValue），
//    不是表里的列 ⇒ 假行必须带上，否则前端拿不到卡头摘要 / ±行数配不上。
const OPLOG_INFO = { round: 3, ts_ms: 111, log_type: 'info', content: '--- 执行轮次 3/9 ---', status: 'ok', seq: 1 }
const OPLOG_WARN = { round: 3, ts_ms: 112, log_type: 'warn', content: '重试了一次', status: 'loop', seq: 2 }
const OPLOG_ERR = { round: 3, ts_ms: 113, log_type: 'error', content: '[工具失败] file_read：open failed', status: 'error', seq: 3 }
const TOOL_DONE = {
  round: 3, ts_ms: 114, log_type: 'tool', content: 'file body', status: 'done', seq: 4,
  tool_name: 'file_read', tool_input: '{"path":"a.txt"}', target: 'a.txt', tool_ms: 5, errormsg: '',
}
const TOOL_FAIL = {
  round: 3, ts_ms: 115, log_type: 'tool', content: '', status: 'error', seq: 5,
  tool_name: 'file_write', tool_input: '{"path":"b.txt"}', target: 'b.txt', tool_ms: 7, errormsg: 'open failed: b.txt',
}
const THINK = { round: 3, ts_ms: 116, log_type: 'think', content: '想了一下', status: 'ok', seq: 6 }
const CONTENT = { round: 3, ts_ms: 117, log_type: 'content', content: '答了一句', status: 'ok', seq: 7 }

console.log('=== 1 库行 → 日志页行（词表归一）===')
const rows = dbLogsToLogRows([OPLOG_INFO, OPLOG_WARN, OPLOG_ERR, TOOL_DONE, TOOL_FAIL, THINK, CONTENT])
check('7 行', rows.length, 7)
check('key 用 hl 前缀（与实时行不撞）', rows[0].key.charAt(0) + rows[0].key.charAt(1), 'hl')
check('时间取库里的 ts_ms', rows[0].ts, 111)
check('轮号取库里的 round', rows[0].round, 3)
check('oplogs info → log_type=other', rows[0].log_type, 'other')
check('oplogs info → status=ok', rows[0].status, 'ok')
check('oplogs warn → status=loop（告警色）', rows[1].status, 'loop')
check('oplogs error → status=error', rows[2].status, 'error')
check('toolcalls → log_type=tool', rows[3].log_type, 'tool')
check("toolcalls status='done' → ok（不算告警）", rows[3].status, 'ok')
check('toolcalls status=error → error', rows[4].status, 'error')
check('工具行的正文 = 工具名 · 目标', rows[3].content, 'file_read · a.txt')
check('工具行带 name/target（去重配对用）', [rows[3].name, rows[3].target], ['file_read', 'a.txt'])
check('think 保留自己的 log_type', rows[5].log_type, 'think')
check('content 保留自己的 log_type', rows[6].log_type, 'content')
check('正文内容原样带出', rows[6].content, '答了一句')
check('空入参不炸', dbLogsToLogRows(null), [])
check('非数组入参不炸', dbLogsToLogRows('nope'), [])
check('坏行（null）跳过', dbLogsToLogRows([null, OPLOG_INFO]).length, 1)

console.log('=== 2 库行取数口径 ===')
checkTrue('DB_LOG_TYPES 含 tool/think/content', DB_LOG_TYPES.includes('tool') && DB_LOG_TYPES.includes('think') && DB_LOG_TYPES.includes('content'))
checkTrue('DB_LOG_TYPES 含 oplogs 的 info/warn/error', DB_LOG_TYPES.includes('info') && DB_LOG_TYPES.includes('warn') && DB_LOG_TYPES.includes('error'))
checkTrue('DB_LOG_MAX 是正数（取最近 N 行）', DB_LOG_MAX > 0)

console.log('=== 3 历史 + 实时合并去重 ===')
// 实时行（runmodel 造的形状）：key 以 l 开头，带 name/target。
const liveTool = { key: 'lt3-1-file_read', ts: 114, round: 3, log_type: 'tool', status: 'ok', content: 'file_read · a.txt', name: 'file_read', target: 'a.txt' }
const liveOther = { key: 'lerr-1', ts: 118, round: 3, log_type: 'other', status: 'error', content: '实时错误行' }
const merged = mergeLogRows(rows, [liveTool, liveOther])
check('合并后 = 库行 + 未配对的实时行', merged.length, 8)
check('同一个工具调用只留一条（留库里的）', merged.filter((r) => r.log_type === 'tool' && r.round === 3).length, 2)
check('库里那份留下了（key=hl…）', merged.some((r) => r.key.charAt(0) === 'h' && r.log_type === 'tool'), true)
check('实时那份被丢掉', merged.some((r) => r.key === 'lt3-1-file_read'), false)
check('库里没有对应行的实时行保留', merged.some((r) => r.key === 'lerr-1'), true)

// 同轮里两次调同一个工具 ⇒ 业务键相同，但**按出现序号配对** ⇒ 两条都在。
const twoTools = [
  { key: 'ha', ts: 10, round: 1, log_type: 'tool', status: 'ok', content: 'x', name: 'shell', target: 'ls' },
  { key: 'hb', ts: 20, round: 1, log_type: 'tool', status: 'ok', content: 'y', name: 'shell', target: 'ls' },
]
const liveTwo = [
  { key: 'l1', ts: 11, round: 1, log_type: 'tool', status: 'ok', content: 'x', name: 'shell', target: 'ls' },
  { key: 'l2', ts: 21, round: 1, log_type: 'tool', status: 'ok', content: 'y', name: 'shell', target: 'ls' },
]
check('同键多次：两条历史 + 两条实时 ⇒ 两条（各配掉一条）', mergeLogRows(twoTools, liveTwo).length, 2)
check('同键多次：只留库里的两条', mergeLogRows(twoTools, liveTwo).every((r) => r.key.charAt(0) === 'h'), true)

// 不同轮不互相配对。
const histR1 = [{ key: 'h1', ts: 10, round: 1, log_type: 'think', status: 'ok', content: 'a' }]
const liveR2 = [{ key: 'l9', ts: 20, round: 2, log_type: 'think', status: 'ok', content: 'b' }]
check('不同轮不配对（两行都在）', mergeLogRows(histR1, liveR2).length, 2)

// 空的实时行 / 空的历史行。
check('历史为空 ⇒ 原样返回实时行', mergeLogRows([], liveR2).length, 1)
check('实时为空 ⇒ 原样返回历史行', mergeLogRows(rows, []).length, rows.length)
check('业务键：工具行 = 类型|轮次|名|目标', logRowKey({ log_type: 'tool', round: 2, name: 'shell', target: 'ls' }), 'tool|2|shell|ls')
check('业务键：正文行 = 类型|轮次', logRowKey({ log_type: 'content', round: 2 }), 'content|2')

console.log('=== 4 reducer：库行回灌进 dbLogs ===')
let st = initialRunModel('A')
st = runReducer(st, { type: 'ev', sid: 'A', ev: { t: 'tool', a: 'file_read', ok: true, r: 3, i: 1, target: 'a.txt' } })
check('实时行进 logs', st.logs.length, 1)
st = runReducer(st, { type: 'hydrateFeed', sid: 'A', rows: { logs: rows } })
check('库行进 dbLogs', st.dbLogs.length, 7)
check('logRows(m) 合并后 = 7 库行 + 1 实时行（工具调用配对掉）', logRows(st).length, 7)
check('logRows(m) 里没有重复的工具行（2 条库行，实时那条已配对）', logRows(st).filter((r) => r.log_type === 'tool').length, 2)
// 复灌：库快照整批替换，不叠加。
st = runReducer(st, { type: 'hydrateFeed', sid: 'A', rows: { logs: dbLogsToLogRows([OPLOG_INFO]) } })
check('复灌后 dbLogs = 新快照（1 行）', st.dbLogs.length, 1)

console.log('=== 5 层级树：库回包 → 消息 / 轮次 / 明细 ===')
// 真实形状（load_session_tree 回包）：一条消息 + 两轮 + 工具 + 运行事件。
const TREE_RAW = {
  messages: [{
    id: 23, model_id: 'M3.1', message: '测试', result_summary: '做完了', result: '正文',
    tasksteps: '<section tp=tasksteps></section>', file_changes: '<changelist></changelist>',
    runstatus: 2, usage_tokens: 29564, performtk: 64.01, createtime: 1, lastupdate: 2,
  }],
  rounds: [
    {
      message_id: 23, round_id: 1, sub_id: 0, ts_ms: 10, model_id: 'M3.1',
      systemmsg: '你是任务执行 Agent', usermsg: '<msg id=23 comment=用户消息>测试</msg>\n', think: '先看看目录', content: '',
      toolcalls: '[]', section: '',
      compressed_ctx: '<roundlist comment=历史轮次记录>\n<compressed id=1-1>\n【上下文摘要】目录清单已拿到\n</compressed>\n</roundlist>\n',
      usage: JSON.stringify({ actual: { context: 5405 }, limits: { context: 262144 } }),
      usage_tokens: 5405, performtk: 98.77,
    },
    {
      message_id: 23, round_id: 2, sub_id: 0, ts_ms: 20, model_id: 'M3.1',
      systemmsg: '你是任务执行 Agent', usermsg: '<msg id=23 comment=用户消息>测试</msg>\n\n<roundlist comment=历史轮次记录>\n<round id=1>\n\t<assistant comment=正文>先看看目录</assistant>\n\t<tool comment=工具调用 >\n\t\t<tool_result/>\n\t</tool>\n</round>\n</roundlist>\n', think: '', content: '环境探测正常',
      toolcalls: '[]', section: '',
      // 本轮异常（复读压缩摘要）：错误信息要能从库里原样进到明细项里。
      error: '模型复读了压缩摘要（把上下文里的压缩摘要当最终回答输出，本轮无工具调用） ⇒ 判定为提前收尾，任务未完成',
      // 老轮次：没有 usage JSON ⇒ 占用只能靠 usage_tokens + 借来的上限。
      usage: '', usage_tokens: 5756, performtk: 325.48,
    },
  ],
  tools: [
    { message_id: 23, round_id: 1, tool_name: 'shell', input: '{"cmd":"dir /b"}', output: 'a.txt', durations_ms: 45, status: 'done', errormsg: '', ts_ms: 11 },
    { message_id: 23, round_id: 1, tool_name: 'file_edit', input: '{}', output: '', durations_ms: 0, status: 'error', errormsg: 'invalid path: path empty', ts_ms: 12 },
    { message_id: 23, round_id: 1, tool_name: 'file_edit', input: '{}', output: '', durations_ms: 0, status: 'error', errormsg: 'invalid path: path empty', ts_ms: 13 },
  ],
  events: [
    { message_id: 23, round_id: 1, logtype: 'info', content: '--- 执行轮次 1/999 ---', ts_ms: 10 },
    { message_id: 23, round_id: 1, logtype: 'error', content: '[工具失败] file_edit：invalid path: path empty', ts_ms: 14 },
  ],
}
const tree = normalizeTree(TREE_RAW)
check('树里有 1 条消息', tree.messages.length, 1)
check('消息下有 2 轮', tree.messages[0].rounds.length, 2)
check('轮号按会话累计轮号', tree.messages[0].rounds.map((r) => r.no), [1, 2])
check('轮次行带 7 类明细（error/system/usermsg/compressed_ctx/think/content/section + 工具/事件另算）', tree.messages[0].rounds[0].details.length, 7)
check('明细带库列名', tree.messages[0].rounds[0].details[1].col, 'systemmsg')
check('空明细不编数（section 空）', tree.messages[0].rounds[0].details.find((d) => d.col === 'section').len, 0)
// 🔴 本轮错误信息（roundlist.error）：排在**最前**，非空时界面标红；正常轮为空。
check('错误明细带库列名 error',
  tree.messages[0].rounds[0].details.find((d) => d.col === 'error').label, '错误')
check('正常轮的错误信息为空（不编数）',
  tree.messages[0].rounds[0].details.find((d) => d.col === 'error').len, 0)
check('异常轮的错误信息原样回填',
  tree.messages[0].rounds[1].details.find((d) => d.col === 'error').text.includes('复读'), true)
// 🔴 输入上下文（roundlist.usermsg）＝ 本轮送进模型的完整输入（不含 system）。
check('输入上下文明细带库列名 usermsg',
  tree.messages[0].rounds[0].details.find((d) => d.col === 'usermsg').label, '输入上下文')
check('输入上下文原文回填（第 1 轮只有 user 段）',
  tree.messages[0].rounds[0].details.find((d) => d.col === 'usermsg').text, '<msg id=23 comment=用户消息>测试</msg>\n')
check('输入上下文带 assistant/tool 历史（第 2 轮）',
  tree.messages[0].rounds[1].details.find((d) => d.col === 'usermsg').text.includes('<assistant comment=正文>'), true)
// 🔴 压缩上下文（roundlist.compressed_ctx）= 压缩后实际发给模型的那份上下文。
check('压缩上下文明细带库列名 compressed_ctx',
  tree.messages[0].rounds[0].details.find((d) => d.col === 'compressed_ctx').label, '压缩上下文')
check('压缩上下文原文回填',
  tree.messages[0].rounds[0].details.find((d) => d.col === 'compressed_ctx').text.includes('【上下文摘要】'), true)
check('没压缩的轮次：压缩上下文为空（不编数）',
  tree.messages[0].rounds[1].details.find((d) => d.col === 'compressed_ctx').len, 0)
check('工具归到第 1 轮', tree.messages[0].rounds[0].tools.length, 2)
check('运行事件归到第 1 轮', tree.messages[0].rounds[0].events.length, 2)

console.log('=== 6 上下文占用：百分比 + 上限三级兜底 ===')
const r1 = tree.messages[0].rounds[0]
const r2 = tree.messages[0].rounds[1]
check('本轮有 usage ⇒ 实际占用 = usage.actual.context', r1.ctx.used, 5405)
check('本轮上限 = usage.limits.context', r1.ctx.limit, 262144)
check('百分比 = 实际 ÷ 上限（5405/262144 = 2.06%）', r1.ctx.ratio.toFixed(4), (5405 / 262144).toFixed(4))
check('known = true', r1.ctx.known, true)
check('本轮有快照 ⇒ 不是借来的', r1.ctx.borrowed, false)
check('老轮次（无 usage JSON）⇒ 实际占用回落 usage_tokens', r2.ctx.used, 5756)
check('老轮次借同会话的上限', r2.ctx.limit, 262144)
check('老轮次标 borrowed（界面要标出来）', r2.ctx.borrowed, true)
check('老轮次也有百分比', r2.ctx.known, true)
check('上限分档：<50% 绿', ctxLevel(0.2, true), '')
check('上限分档：50~80% 黄', ctxLevel(0.6, true), 'mid')
check('上限分档：≥80% 红', ctxLevel(0.9, true), 'high')
check('上限未知 ⇒ na（不编数）', ctxLevel(0.9, false), 'na')
check('完全没有上限 ⇒ 百分比「—」', ctxText({ used: 100, limit: 0, ratio: 0, known: false }).pct, '—')
check('会话兜底：取任一轮的 limits.context', sessionLimitOf([{ usage: '' }, { usage: JSON.stringify({ limits: { context: 999 } }) }]), 999)
check('会话兜底：都没有 ⇒ 0', sessionLimitOf([{ usage: '' }]), 0)
// 第三级兜底：模型库 context_window（老轮次没有 usage JSON 时借它）。
const mctx = roundCtx({ usage: '', usage_tokens: 100 }, 0, 8192)
check('模型库兜底：上限 = 8192', mctx.limit, 8192)
check('模型库兜底：实际占用仍来自 usage_tokens', mctx.used, 100)
check('模型库兜底：标 borrowed', mctx.borrowed, true)
check('模型库兜底：source=model', mctx.source, 'model')
check('本轮快照：source=own', roundCtx({ usage: JSON.stringify({ actual: { context: 1 }, limits: { context: 2 } }) }, 9, 9).source, 'own')
check('同会话借：source=session', roundCtx({ usage: '', usage_tokens: 1 }, 9, 9).source, 'session')
check('模型库兜底优先级低于同会话', roundCtx({ usage: '', usage_tokens: 1 }, 9, 8192).limit, 9)
// 模型库兜底只在**整会话都没有** usage 上限时才生效（②优先于③）。
const noLimitRaw = {
  ...TREE_RAW,
  rounds: TREE_RAW.rounds.map((r) => ({ ...r, usage: JSON.stringify({ actual: { context: r.usage_tokens } }) })),
}
check('树带模型库上限时老轮次也能算出百分比',
  normalizeTree({ ...noLimitRaw, context_window: 8192 }).messages[0].rounds[1].ctx.limit, 8192)
check('同会话有上限时优先用它（不退回模型库）',
  normalizeTree({ ...TREE_RAW, context_window: 8192 }).messages[0].rounds[1].ctx.limit, 262144)

console.log('=== 7 连续同因失败聚合 ===')
const g = tree.messages[0].rounds[0].tools
check('3 个工具 → 2 组（2 次同因失败合成 1 组）', g.length, 2)
check('成功的那组 count=1', g[0].count, 1)
check('失败的那组 count=2（连续同因）', g[1].count, 2)
check('失败组带失败原因', g[1].err, 'invalid path: path empty')
check('失败组 ok=false', g[1].ok, false)
// 不同失败原因**不**合并。
const g2 = groupTools([
  { tool_name: 'a', status: 'error', errormsg: 'x' },
  { tool_name: 'a', status: 'error', errormsg: 'y' },
])
check('失败原因不同 ⇒ 不合并', g2.length, 2)
// 中间隔了成功行 ⇒ 不合并（只合并连续的）。
const g3 = groupTools([
  { tool_name: 'a', status: 'error', errormsg: 'x' },
  { tool_name: 'b', status: 'done', errormsg: '' },
  { tool_name: 'a', status: 'error', errormsg: 'x' },
])
check('不连续 ⇒ 不合并', g3.length, 3)

console.log('=== 8 实时行归位 ===')
const liveRows = [
  { key: 'lx1', ts: 30, round: 2, log_type: 'tool', status: 'ok', content: 'shell · dir' },
  { key: 'lx2', ts: 31, round: 9, log_type: 'other', status: 'error', content: '实时错误' },
]
const treeLive = attachLive(tree, liveRows)
check('实时组置顶', treeLive.messages[0].key, 'mlive')
check('原消息顺延到第 2 位', treeLive.messages[1].key, 'm23')
check('实时行挂到最后一轮的同号轮次', treeLive.messages[1].rounds[1].live.length, 1)
check('对不上轮号的实时行进「实时（未落库）」组', treeLive.messages[0].live, true)
check('实时组里的轮次是 9', treeLive.messages[0].rounds[0].no, 9)
check('原树不被改动（纯函数）', tree.messages[0].rounds[1].live.length, 0)
check('无实时行 ⇒ 原样返回', attachLive(tree, []), tree)

console.log('=== 9 reducer：树回灌进 dbTree ===')
let st2 = initialRunModel('B')
check('初始 dbTree = null', st2.dbTree, null)
st2 = runReducer(st2, { type: 'hydrateFeed', sid: 'B', rows: { tree: TREE_RAW } })
check('回灌后 dbTree 有 1 条消息', st2.dbTree.messages.length, 1)
check('dbTree 已归一（轮次节点带 ctx）', st2.dbTree.messages[0].rounds[0].ctx.known, true)
// 实时事件：轮号对得上 ⇒ 挂进那一轮；对不上 ⇒ 进「实时（未落库）」组。
// （用 tool 事件：它的轮号走事件自带的 r；log 事件的轮号取模型当前轮 s.round。）
st2 = runReducer(st2, { type: 'ev', sid: 'B', ev: { t: 'tool', a: 'shell', ok: true, r: 2, i: 1, target: 'dir' } })
st2 = runReducer(st2, { type: 'ev', sid: 'B', ev: { t: 'tool', a: 'grep', ok: false, r: 9, i: 1, target: 'x' } })
const withLive = logTreeOf(st2)
check('轮号对得上的实时行挂进那一轮', withLive.messages[1].rounds[1].live.length, 1)
check('对不上的实时行 ⇒ 多出「实时（未落库）」组', withLive.messages.length, 2)
check('实时组置顶', withLive.messages[0].key, 'mlive')
check('复灌：树是快照（整批替换，不叠加）', (st2 = runReducer(st2, { type: 'hydrateFeed', sid: 'B', rows: { tree: TREE_RAW } })).dbTree.messages.length, 1)

console.log('=== 10 「只看告警」过滤 ===')
const alertTree = filterTree(tree, 'alert')
check('只留有告警的轮次', alertTree.messages[0].rounds.length, 1)
check('留的是有失败的那一轮', alertTree.messages[0].rounds[0].no, 1)
check('轮内只留失败工具组', alertTree.messages[0].rounds[0].tools.length, 1)
check('轮内只留 error 事件', alertTree.messages[0].rounds[0].events.length, 1)
check('普通明细行被滤掉', alertTree.messages[0].rounds[0].details.length, 0)
check("filter='all' ⇒ 原样", filterTree(tree, 'all'), tree)

console.log('=== 11 树统计（左栏导航用）===')
const stats = treeStats(tree)
check('统计到 2 轮', stats.rounds.length, 2)
check('告警数 = 1 次失败 + 1 条 error 事件', stats.alerts, 2)
check('每轮带占用（导航要显示百分比）', stats.rounds[0].ctx.known, true)

console.log('=== 12 源码层：明细行整行可点（防复活）===')
const logTreeJsx = readSrc('src/components/zone/pages/LogTree.jsx')
const shellD = readSrc('src/styles/bands/shell_d.scss')
// 明细行根节点挂 onClick ⇒ 点行内任意位置都展开/收缩（不必精确点箭头图标）。
checkTrue('明细行根节点挂了 onClick（整行可点）',
  /className=\{`lt-det[\s\S]{0,160}onClick=\{onToggle\}/.test(logTreeJsx))
// 箭头按钮自己 stopPropagation ⇒ 点图标不会连同行触发两次（双触发 = 点了等于没点）。
checkTrue('箭头按钮 stopPropagation（点图标只触发一次）',
  /className="lt-tg"[\s\S]{0,160}stopPropagation/.test(logTreeJsx))
// 展开块内部 stopPropagation ⇒ 块里选字/复制不会把这一行收起。
checkTrue('展开块挂 onClick 且内部 stopPropagation',
  /className="lt-open" onClick=\{onClick\}/.test(logTreeJsx)
  && /onClick=\{\(e\) => e\.stopPropagation\(\)\}/.test(logTreeJsx))
// 样式层：整行可点 ⇒ 光标是 pointer（用户看得见「这行能点」）。
checkTrue('shell_d.scss 里 .lt-det 有 cursor:pointer',
  /\.lt-det \{[\s\S]{0,400}cursor:pointer/.test(shellD))

console.log('=== 13 压缩标签行(rtype=1)：不进轮次列表、单独挂到所属轮次 ===')
// 真实形状：压缩行与它所属的普通轮**同轮号**（round_id=1），靠 rtype 区分。
const TREE_COMPRESS = {
  messages: [{ id: 23, model_id: 'M3.1', message: '测试', runstatus: 2 }],
  rounds: [
    {
      message_id: 23, round_id: 1, sub_id: 0, rtype: 1, ts_ms: 10,
      systemmsg: '你是上下文压缩助手', usermsg: '## 用户当前需求\n测试\n\n## 工具执行结果\n目录清单',
      think: '先看素材', content: '【上下文摘要】目录清单已拿到', toolcalls: '', section: '',
      compressed_ctx: '',
      usage: JSON.stringify({ compress: { ctx_bytes: 60000, material_bytes: 15360, summary_bytes: 2048, material_pct: 25.6, summary_pct: 3.4, targets: 7 } }),
      usage_tokens: 1234, performtk: 12.5,
    },
    {
      message_id: 23, round_id: 1, sub_id: 0, rtype: 0, ts_ms: 11,
      systemmsg: '你是任务执行 Agent', usermsg: '<msg id=23 comment=用户消息>测试</msg>\n', think: '', content: '做完了',
      toolcalls: '[]', section: '', compressed_ctx: '<msg id=23 comment=用户消息>测试</msg>\n',
      usage: JSON.stringify({ actual: { context: 5405 }, limits: { context: 262144 } }),
      usage_tokens: 5405, performtk: 98.77,
    },
  ],
  tools: [{ message_id: 23, round_id: 1, tool_name: 'shell', input: '{}', output: 'a.txt', durations_ms: 45, status: 'done', errormsg: '', ts_ms: 12 }],
  events: [],
}
const cTree = normalizeTree(TREE_COMPRESS)
check('压缩行不进轮次列表（否则跟普通轮抢工具卡/事件）', cTree.messages[0].rounds.length, 1)
check('压缩行单独挂在消息上', cTree.messages[0].compress.length, 1)
check('压缩行归到第 1 轮', cTree.messages[0].compress[0].no, 1)
check('压缩行文案精简：压缩上下文 + 两个百分比',
  cTree.messages[0].compress[0].label, '压缩上下文  25.6% -> 3.4%')
check('压缩行带发给 LLM 的 system 原文', cTree.messages[0].compress[0].system, '你是上下文压缩助手')
check('压缩行带发给 LLM 的 user 原文', cTree.messages[0].compress[0].user.includes('工具执行结果'), true)
check('压缩行带收到的摘要', cTree.messages[0].compress[0].content, '【上下文摘要】目录清单已拿到')
check('压缩行带收到的思考', cTree.messages[0].compress[0].think, '先看素材')
check('工具仍归普通轮（不被压缩行抢走）', cTree.messages[0].rounds[0].tools.length, 1)
check('没有统计段 ⇒ 只显示「压缩上下文」（不编数）', compressLabel({ usage: '' }), '压缩上下文')
check('统计段没有 ctx_bytes ⇒ 同样不编数',
  compressLabel({ usage: JSON.stringify({ compress: { material_pct: 25.6 } }) }), '压缩上下文')
// 源码层：压缩行渲染成一行居中文字 + 两边横杠（不再堆一堆明细行）。
checkTrue('LogTree.jsx 里有压缩行组件（居中文字 + 横杠）',
  /lt-crule/.test(logTreeJsx) && /lt-clabel/.test(logTreeJsx))
checkTrue('压缩行默认折叠（点开才看收发原文）',
  /lt-compress/.test(logTreeJsx) && /lt-cbody/.test(logTreeJsx))

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-toollog.mjs 同款 —— 打包器解决「package.json 无
// type:module + src 里 import 不带扩展名」两件事，且与真实构建同口径）：
//   ./node_modules/.bin/esbuild selftest-logrdb.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/logrdb_selftest.bundle.mjs && node tmp/logrdb_selftest.bundle.mjs
//
//   1) 库行 → 日志页行：词表归一（oplogs 的 info|warn|error → other + status）
//   2) toolcalls.status='done' → 'ok'（不把成功行当告警）
//   3) 历史 + 实时合并：同一业务键配对去重（同轮两次调同一工具不被误删）
//   4) reducer：hydrateFeed 把库行灌进 dbLogs，logRows(m) 合并输出
//   5) 层级树：库回包 → 消息 / 轮次 / 明细（保留父子关系）
//   6) 上下文占用：百分比 + 上限三级兜底（老轮次借同会话的上限并标 borrowed）
//   7) 连续同因失败聚合（5 次同样的失败不铺 5 行）
//   8) 实时行归位（对不上轮号的进「实时（未落库）」组）
//   9) reducer：hydrateFeed 把树灌进 dbTree，logTreeOf(m) 归位实时行
//  10) 「只看告警」过滤（只留有告警的轮次 + 轮内的失败工具/error 事件）
//  11) 树统计（左栏导航用）
//  12) 源码层：明细行**整行可点**（点行内任意位置都展开/收缩，不必精确点箭头图标）
//  13) 压缩标签行(rtype=1)：不进轮次列表、单独挂到所属轮次；行面只一行精简文字
