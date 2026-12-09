// selftest-toollog.mjs —— 历史会话工具执行行恢复的纯函数自检
//
// 覆盖（恢复链路的解析侧；数据真源 = **toolcalls 表真实列** + messagelist.file_changes）：
const { toolLogsToFeedRows, parseFileChanges } =
  await import('./src/lib/toolLogRows.js')
// reducer 侧的回灌语义（runmodel.js 无 window 依赖，可直接打包进来测）
const { initialRunModel, runReducer } = await import('./src/lib/runmodel.js')
// 实时 tool 事件 → feed 行（±行数走 al/rm 两个**独立**计数）
const { toolToFeedRow, toolHeadSummary } = await import('./src/lib/logclassify.js')
// 工具卡跨源去重（实时行 vs 历史行，按后端给的去重标签配对）
const { dedupeHydratedByTag, tagOf } = await import('./src/lib/toolTag.js')
// 静态契约用：读组件源码，钉住「行文本字段名」
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

// 定位 webui 根：bundle 落在 webui/tmp/（→ 上级），或运行时 cwd 就是 webui。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'ToolCard.jsx'))) return c
  }
  return path.resolve(here, '..')
}
function readSrc(rel) {
  return fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
}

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

// 一条「真形状」的历史工具行（load_session_logs 回包）。
// 🔴 target 是**后端按工具声明的 target_path 从入参算好后回传的**（toolTargetValue），
//    不是 toolcalls 表里的列 ⇒ 假行必须带上，否则卡头摘要与 ±行数都配不上。
const WRITE_ROW = {
  round: 2, ts_ms: 12, log_type: 'tool', content: 'written', status: 'done', seq: 0,
  tool_name: 'file_write', tool_input: '{"path":"test.txt","content":"hi"}', target: 'test.txt', tool_ms: 5,
  file_changes: '<changelist>\n<filechange action="file_write" ok="true" size="1kb" addlines="3" removelines="1" ms="5">./test.txt</filechange>\n</changelist>',
}

console.log('=== 1 真实列 → feed 行 ===')
const feed = toolLogsToFeedRows([WRITE_ROW])
check('1 行', feed.length, 1)
check('name', feed[0].name, 'file_write')
check('ok（status != error）', feed[0].ok, true)
check('target 用后端算好的主目标', feed[0].target, 'test.txt')
check('ms 走 fmtMs', feed[0].ms, '5 ms')
check('out = 工具输出', feed[0].out, 'written')
check('params = 入参 JSON', feed[0].params, ['{"path":"test.txt","content":"hi"}'])
check('round', feed[0].round, 2)
check('key 用 h 前缀（与实时 t… 不冲突）', feed[0].key.charAt(0), 'h')
check('group 归类', feed[0].group, '写入')

console.log('=== 2 变更清单 XML → ±行数（按归一路径匹配）===')
check('+3', feed[0].plus, '+3')
check('−1', feed[0].minus, '−1')
check('路径归一（./ 前缀 + 大小写）',
  parseFileChanges('<filechange addlines="2" removelines="0">./Sub/Dir/A.TXT</filechange>')['sub/dir/a.txt'].added, 2)

console.log('=== 3 坏数据绝不 throw（降级不编数）===')
check('后端没给 target ⇒ 空（前端不自己猜入参）', toolLogsToFeedRows([
  { log_type: 'tool', tool_name: 'shell', tool_input: 'not-json', status: 'done' },
])[0].target, '')
check('XML 畸形 → 无 ±行数', toolLogsToFeedRows([
  { log_type: 'tool', tool_name: 'file_write', tool_input: '{"path":"a.txt"}', target: 'a.txt', status: 'done',
    file_changes: '<changelist><filechange' },
])[0].plus, '')
check('空入参不炸', toolLogsToFeedRows(null), [])
check('非数组入参不炸', toolLogsToFeedRows('nope'), [])
check('status=error → ok=false', toolLogsToFeedRows([
  { log_type: 'tool', tool_name: 'shell', tool_input: '{}', status: 'error' },
])[0].ok, false)

console.log('=== 4 只留 tool/mcp 且无工具名的行跳过 ===')
const logs = [
  { round: 1, ts_ms: 10, log_type: 'tool', content: 'x', status: 'done', tool_name: 'file_read', tool_input: '{"path":"a.txt"}', tool_ms: 1 },
  { round: 1, ts_ms: 11, log_type: 'think', content: '思考', status: 'ok' },
  { round: 1, ts_ms: 12, log_type: 'tool', content: 'y', status: 'done' },   // 老数据：没有工具名 ⇒ 跳过
  { round: 2, ts_ms: 13, log_type: 'mcp', content: 'z', status: 'error', tool_name: 'read_file', tool_input: '{}', tool_ms: 7 },
]
const f2 = toolLogsToFeedRows(logs)
check('2 行', f2.length, 2)
check('tool_name 缺失的行被跳过', f2.map((r) => r.name), ['file_read', 'read_file'])
check('step 递增（键唯一）', f2.map((r) => r.step), [0, 1])

console.log('=== 5 reducer：回灌语义 ===')
let st = initialRunModel('A')   // 回灌目标会话
st = runReducer(st, { type: 'ev', sid: 'A', ev: { t: 'tool', a: 'shell', ok: true, r: 1, i: 1 } })
check('实时行进 feed', st.feed.length, 1)
const h = { feed: toolLogsToFeedRows(logs) }
st = runReducer(st, { type: 'hydrateFeed', sid: 'A', rows: h })
check('历史在前、实时在后', st.feed.map((r) => r.key.charAt(0)), ['h', 'h', 't'])
check('实时行未被历史挤掉', st.feed.filter((r) => r.key.charAt(0) === 't').length, 1)
st = runReducer(st, { type: 'hydrateFeed', sid: 'A', rows: { feed: toolLogsToFeedRows([logs[3]]) } })
check('同一会话复灌：h 行整批替换不叠加',
  [st.feed.filter((r) => r.key.charAt(0) === 'h').length,
   st.feed.filter((r) => r.key.charAt(0) === 't').length], [1, 1])

console.log('=== 6 同 (round,step) 的「运行中」事件覆盖「结果」事件（不重复出行）===')
let st2 = initialRunModel('C')
st2 = runReducer(st2, { type: 'ev', sid: 'C', ev: { t: 'tool', a: 'shell', ok: true, r: 1, i: 1, run: true } })
check('1 行（运行中）', st2.feed.length, 1)
check('running=true', st2.feed[0].running, true)
st2 = runReducer(st2, { type: 'ev', sid: 'C', ev: { t: 'tool', a: 'shell', ok: false, r: 1, i: 1, out: 'boom', ms: 12 } })
check('仍是 1 行（覆盖不是追加）', st2.feed.length, 1)
check('running=false', st2.feed[0].running, false)
check('ok=false（结果覆盖运行中）', st2.feed[0].ok, false)
check('out 落上', st2.feed[0].out, 'boom')

console.log('=== 7 diff 事件：按「轮次+步号」存逐行块 ===')
let st3 = initialRunModel('D')
st3 = runReducer(st3, { type: 'ev', sid: 'D', ev: { t: 'diff', file: 'a.txt', r: 1, i: 1,
  hunks: [{ os: 1, ns: 1, l: [{ k: ' ', o: 1, n: 1, t: 'keep' }, { k: '-', o: 2, n: 0, t: 'old' }, { k: '+', o: 0, n: 2, t: 'new' }] }] } })
check('stepDiffs 有 1 条', Object.keys(st3.stepDiffs).length, 1)
check('键 = 轮次-步号', Object.keys(st3.stepDiffs)[0], '1-1')
check('逐行块 3 行', st3.stepDiffs['1-1'].hunks[0].lines.length, 3)
check('stepDiffs 带文件名', st3.stepDiffs['1-1'].file, 'a.txt')

console.log('=== 8 逐行块的「行文本字段名」契约（产出方与消费方必须读同一个键）===')
// 🔴 2026-10-20 真 bug：normHunks 产出的字段叫 `text`，而对话区工具卡读的是 `l.t`
//   ⇒ 逐行 diff 只剩行号、**文本永远渲染不出来**。
//   ⇒ 这里把「产出字段名 ↔ 消费方读法」钉死，改名/改键都会被拦下。
const lineKeys = st3.stepDiffs['1-1'].hunks[0].lines
check('行文本字段名 = text', Object.prototype.hasOwnProperty.call(lineKeys[0], 'text'), true)
check('上下文行文本非空', lineKeys[0].text, 'keep')
check('删除行文本', lineKeys[1].text, 'old')
check('新增行文本', lineKeys[2].text, 'new')
const toolCardSrc = readSrc(path.join('src', 'components', 'zone', 'col', 'ToolCard.jsx'))
const runmodelSrc = readSrc(path.join('src', 'lib', 'runmodel.js'))
check('runmodel/normHunks 产出 text 字段', /text\s*:\s*String\(d\.t/.test(runmodelSrc), true)
// 锚定 **JSX 表达式**（`{l.x`）而不是裸 token —— 注释里提到旧键名不算违规。
check('ToolCard 读 l.text', /\{\s*l\.text\b/.test(toolCardSrc), true)
check('ToolCard 不再读 l.t（旧的错键）', /\{\s*l\.t\b/.test(toolCardSrc), false)

console.log('=== 9 实时 tool 行：±行数走 al/rm（增删各自独立，不拿净值糊弄）===')
// dl 是**行数净增量**（加 3 删 1 ⇒ dl=+2）；拿它当「新增行数」会少报、且永远报不出删除 ⇒
// 协议另开 al（新增行数）/ rm（删除行数）两个字段。
const row = toolToFeedRow({ t: 'tool', a: 'file_write', ok: true, r: 2, i: 1, dl: 2, db: 12, al: 3, rm: 1 })
check('plus = 新增行数', row.plus, '+3')
check('minus = 删除行数', row.minus, '−1')
check('name', row.name, 'file_write')
check('key = t<轮>-<步>-<名>', row.key, 't2-1-file_write')
check('round/step', [row.round, row.step], [2, 1])
// 🔴 只有净值 dl、没有 al/rm 时：**不显示** ±（宁可没有，不给错数）
const rowNoCounts = toolToFeedRow({ t: 'tool', a: 'file_write', ok: true, r: 2, i: 1, dl: 2 })
check('无 al/rm ⇒ plus 空', rowNoCounts.plus, '')
check('无 al/rm ⇒ minus 空', rowNoCounts.minus, '')
check('无 al/rm ⇒ 不拿净值冒充', rowNoCounts.delta, '+2')
// 实时 tool 行同样按 al/rm 出 ±（对话区工具卡的 ± chip 与逐行块同源）
let st4 = initialRunModel('E')
st4 = runReducer(st4, { type: 'ev', sid: 'E', ev: { t: 'tool', a: 'file_write', ok: true, r: 1, i: 1, target: 'a.txt', al: 3, rm: 1 } })
check('feed 行的 ± 走 al/rm', [st4.feed[0].plus, st4.feed[0].minus], ['+3', '−1'])

console.log('=== 10 卡头摘要：显示写入路径 / 命令参数（用户 2026-10-25 报障）===')
// 🔴 协议字段 desc 在 midware 端恒等于**工具名**（uipc_emit.cpp: w.desc = action）
//   ⇒ 早前卡头显示成字面量 "file_write" / "shell"。真源是 target（主目标：路径 / 命令）。
const writeRow = toolToFeedRow({ t: 'tool', a: 'file_write', desc: 'file_write', target: 'st3/12.txt', ok: true, r: 1, i: 1 })
check('file_write 摘要 = 写入的 path', writeRow.summary, 'st3/12.txt')
const shellRow = toolToFeedRow({ t: 'tool', a: 'shell', desc: 'shell', target: 'dir /b st3', ok: true, r: 1, i: 2 })
check('shell 摘要 = cmd 参数内容', shellRow.summary, 'dir /b st3')
const noTargetRow = toolToFeedRow({ t: 'tool', a: 'read_file', desc: 'read_file', ok: true, r: 1, i: 3 })
check('没有 target（老数据 / MCP 工具）⇒ 退到工具名', noTargetRow.summary, 'read_file')

// 卡头摘要的唯一口径（ToolCard.jsx 用它）：失败优先显示原因；超限自动隐藏多出来的部分。
check('卡头摘要：成功时取 summary', toolHeadSummary(writeRow), 'st3/12.txt')
const failRow = { ...writeRow, ok: false, err: 'old_string not found' }
check('卡头摘要：失败时优先显示失败原因', toolHeadSummary(failRow), 'old_string not found')
const longRow = { ...writeRow, target: 'x'.repeat(120), summary: 'x'.repeat(120) }
check('卡头摘要：超限自动截断（隐藏多出来的部分）', toolHeadSummary(longRow).length, 61)
checkTrue('卡头摘要：截断后带省略号', toolHeadSummary(longRow).endsWith('…'))
check('卡头摘要：空行模型不炸', toolHeadSummary(null), '')

console.log('=== 11 🔴 工具卡去重：实时行与历史行按「去重标签」配对（一次调用只出一张卡）===')
// 后端在实时 tool 事件里带 tag（= toolcalls.tag 落库值）⇒ 前端按标签把两边配成同一次调用。
const tagged = toolToFeedRow({ t: 'tool', a: 'shell', ok: true, r: 1, i: 1, tag: 'abc123def456' })
check('实时行带 tag', tagged.tag, 'abc123def456')
check('实时行键 = t<标签>', tagged.key, 'tabc123def456')
const histRows = toolLogsToFeedRows([
  { round: 1, ts_ms: 1, log_type: 'tool', content: 'x', status: 'done', tool_name: 'shell',
    tool_input: '{}', tool_ms: 3, tag: 'abc123def456' },
])
check('历史行带 tag', histRows[0].tag, 'abc123def456')
check('历史行键 = h<标签>', histRows[0].key, 'habc123def456')
// 合并：实时 + 历史（同一个标签）⇒ 只留一张卡（留实时那份：带 running→完成 的状态迁移）。
let st5 = initialRunModel('F')
st5 = runReducer(st5, { type: 'ev', sid: 'F', ev: { t: 'tool', a: 'shell', ok: true, r: 1, i: 1, tag: 'abc123def456' } })
st5 = runReducer(st5, { type: 'hydrateFeed', sid: 'F', rows: { feed: histRows } })
check('同一次调用只出一张卡', st5.feed.length, 1)
check('留的是实时那份', st5.feed[0].key.charAt(0), 't')
// 不同标签 ⇒ 两次不同的调用 ⇒ 两张卡。
const histRows2 = toolLogsToFeedRows([
  { round: 1, ts_ms: 1, log_type: 'tool', content: 'x', status: 'done', tool_name: 'shell',
    tool_input: '{}', tool_ms: 3, tag: 'zzz999999999' },
])
st5 = runReducer(st5, { type: 'hydrateFeed', sid: 'F', rows: { feed: histRows2 } })
check('不同调用仍是两张卡', st5.feed.length, 2)
// 老数据（没有标签）⇒ 不参与跨源去重（历史事实，不编标签）。
const legacyRows = toolLogsToFeedRows([
  { round: 1, ts_ms: 1, log_type: 'tool', content: 'x', status: 'done', tool_name: 'shell', tool_input: '{}' },
])
check('老数据行键仍用 h<下标>', legacyRows[0].key, 'h0')
check('老数据行 tag 为空', legacyRows[0].tag, '')
check('tagOf 对空行不炸', tagOf(null), '')
check('去重：老数据行原样保留', dedupeHydratedByTag(legacyRows, [tagged]).kept.length, 1)
check('去重：同标签的历史行被丢掉', dedupeHydratedByTag(histRows, [tagged]).kept.length, 0)
check('去重：实时行原样返回', dedupeHydratedByTag(histRows, [tagged]).live.length, 1)

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-settings.mjs 同款 —— 打包器解决「package.json 无
// type:module + src 里 import 不带扩展名」两件事，且与真实构建同口径）：
//   ./node_modules/.bin/esbuild selftest-toollog.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/toollog_selftest.bundle.mjs && node tmp/toollog_selftest.bundle.mjs
//
//   1) 真实列 → feed 行：工具名 / 入参目标 / 耗时 / 输出 / 成败
//   2) 变更清单 XML → ±行数（按归一路径匹配）
//   3) 坏数据绝不 throw：入参不是 JSON / XML 畸形 / 缺列 ⇒ 降级不编数
//   4) toolLogsToFeedRows：按 log_type 过滤、无工具名的行跳过、key 用 'h' 前缀
//   5) reducer：回灌语义（抢跑挂起 / 复灌整批替换 / 实时行不受影响）
//   6) diff 逐行块：行**文本字段名契约**（normHunks 产出 vs 消费方读法）
//  11) 🔴 工具卡去重：实时行与历史行按后端给的 tag 配对（同一次调用只出一张卡）
