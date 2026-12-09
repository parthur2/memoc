// selftest-roundusage.mjs —— 轮次「上下文占用」链路自检（纯函数 + 前后端静态契约）
//
// 覆盖：
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

// sessions.js → bridge.js 在**模块顶层**注册 window.onCppResult ⇒ node 里补个最小壳。
globalThis.window = globalThis.window || {}

const { parseUsage, contextUsage, fmtTokens, fmtPct, fmtMs, isEst, ctxBadgeText, usageRows } =
  await import('./src/lib/roundUsage.js')
const { setBlockUsage } = await import('./src/lib/roundBlocks.js')
const { sessionReducer, initialSessionState } = await import('./src/lib/sessions.js')
const { historyMsg } = await import('./src/lib/appMessages.js')

// 真实样本（用户 2026-10-23 给的 roundlist.usage 原文）。
const SAMPLE = '{"actual":{"context":5835,"input":5296,"output":539},"cached_tokens":0,' +
  '"completion_tokens":539,"decode_ms":10643,"est_fields":["user_tokens","tool_tokens",' +
  '"tool_call_tokens","tool_result_tokens"],"latency_ms":13742,"limits":{"context":262144,' +
  '"input":131072,"output":131072},"prompt_tokens":5296,"source":"provider","tool_call_tokens":4,' +
  '"tool_result_tokens":195,"tool_tokens":199,"total_tokens":5835,"ttft_ms":2686,"v":1}'

// 定位仓库根：bundle 落在 webui/tmp/（→ 上级）或运行时 cwd 就是 webui。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'Conv.jsx'))) return c
  }
  return path.resolve(here, '..')
}
function repoRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..', '..'), path.resolve(here, '..', '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'midware'))) return c
  }
  return path.resolve(here, '..', '..')
}
function readSrc(rel) {
  return fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
}
function readCpp(rel) {
  return fs.readFileSync(path.join(repoRoot(), rel), 'utf8')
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
    console.log(`FAIL  ${name}  => 实际 ${a} / 期望 ${e}`)
  }
}
function checkTrue(name, actual) { check(name, !!actual, true) }

// ---------- 1. 解析 ----------
check('解析/合法 JSON → 对象', !!parseUsage(SAMPLE), true)
check('解析/空串 → null', parseUsage(''), null)
check('解析/非法 JSON → null（不抛）', parseUsage('{oops'), null)
check('解析/数组 → null', parseUsage('[1,2]'), null)
check('解析/非字符串 → null', parseUsage(null), null)

// ---------- 2. 上下文占比（分母 = 模型配置的 context_window） ----------
const u = parseUsage(SAMPLE)
const c = contextUsage(u)
check('占比/实际占用 = actual.context', c.used, 5835)
check('占比/上限 = limits.context（模型配置快照）', c.limit, 262144)
check('占比/上限已知', c.known, true)
check('占比/比例 = 实际 ÷ 上限', Math.abs(c.ratio - 5835 / 262144) < 1e-12, true)
check('占比/上限未知（limits.context=0）⇒ known=false',
  contextUsage({ actual: { context: 10 }, limits: { context: 0 } }).known, false)
check('占比/没有 usage ⇒ known=false', contextUsage(null).known, false)

// ---------- 3. 数字格式化 ----------
check('格式化/5835 → 5.7K', fmtTokens(5835), '5.7K')
check('格式化/262144 → 256K', fmtTokens(262144), '256K')
check('格式化/131072 → 128K', fmtTokens(131072), '128K')
check('格式化/539 → 539', fmtTokens(539), '539')
check('格式化/0 → 0', fmtTokens(0), '0')
check('格式化/非法值 → 0', fmtTokens('x'), '0')
check('百分比/2.22656% → 2.23%', fmtPct(5835 / 262144, true), '2.23%')
check('百分比/0.4113% → 0.41%', fmtPct(539 / 131072, true), '0.41%')
check('百分比/未知上限 → —', fmtPct(0.5, false), '—')
check('百分比/极小 → <0.1%', fmtPct(0.0005, true), '<0.1%')
check('耗时/2686ms → 2.69s', fmtMs(2686), '2.69s')
check('耗时/500ms → 500ms', fmtMs(500), '500ms')
check('耗时/0 → —', fmtMs(0), '—')

// ---------- 4. 估算标记 ----------
check('估算/user_tokens 是本地估算', isEst(u, 'user_tokens'), true)
check('估算/prompt_tokens 不是估算', isEst(u, 'prompt_tokens'), false)

// ---------- 5. 徽标文案 ----------
check('徽标/文案 = ctx 5.7K / 256K · 2.23%', ctxBadgeText(u), 'ctx 5.7K / 256K · 2.23%')
check('徽标/没有 usage → 空串', ctxBadgeText(null), '')
check('徽标/上限未知 → 只显示实际占用',
  ctxBadgeText({ actual: { context: 5835 }, limits: { context: 0 } }), 'ctx 5.7K')

// ---------- 6. 明细表 ----------
const rows = usageRows(u)
check('明细表/行数 = 14', rows.length, 14)
check('明细表/分组顺序',
  [...new Set(rows.map((r) => r.group))],
  ['上下文占用', 'Token 明细', '耗时', '来源'])
const rowOf = (g, l) => rows.find((r) => r.group === g && r.label === l) || {}
check('明细表/实际占用行', rowOf('上下文占用', '实际占用').value, '5.7K / 256K')
check('明细表/实际占用行占比', rowOf('上下文占用', '实际占用').pct, '2.23%')
check('明细表/输入行', rowOf('上下文占用', '输入').value, '5.2K / 128K')
check('明细表/输入行占比', rowOf('上下文占用', '输入').pct, '4.04%')
check('明细表/输出行', rowOf('上下文占用', '输出').value, '539 / 128K')
check('明细表/输出行占比', rowOf('上下文占用', '输出').pct, '0.41%')
check('明细表/合计行', rowOf('Token 明细', '合计').value, '5.7K')
check('明细表/工具占用行（含入参/结果拆分）',
  rowOf('Token 明细', '工具占用').sub, '入参 4 + 结果 195')
check('明细表/工具占用标估算', rowOf('Token 明细', '工具占用').sub.includes('入参'), true)
check('明细表/缓存命中行', rowOf('Token 明细', '缓存命中').value, '0')
check('明细表/首字延迟行', rowOf('耗时', '首字延迟').value, '2.69s')
check('明细表/解码行', rowOf('耗时', '解码').value, '10.64s')
check('明细表/轮次耗时行', rowOf('耗时', '轮次耗时').value, '13.74s')
check('明细表/来源行', rowOf('来源', '数据来源').value, '服务端真值')
check('明细表/估算字段行', rowOf('来源', '估算字段').value, '4 项')
check('明细表/没有 usage → 空表', usageRows(null).length, 0)

// ---------- 7. 轮块写 usage ----------
const blocks0 = [{ round: 1, text: 'a', reasoning: '', live: false }]
const blocks1 = setBlockUsage(blocks0, 1, SAMPLE)
check('轮块/写到对应轮', blocks1[0].usage, SAMPLE)
check('轮块/别的轮不受影响', blocks1.length, 1)
const blocks2 = setBlockUsage(blocks0, 2, SAMPLE)
check('轮块/轮不存在 ⇒ 新建一块', blocks2.length, 2)
check('轮块/新块的轮号', blocks2[1].round, 2)
check('轮块/空串 ⇒ 不动', setBlockUsage(blocks0, 1, '') === blocks0, true)
check('轮块/空数组 + 有 usage ⇒ 建块', setBlockUsage([], 3, SAMPLE).length, 1)

// ---------- 8. sessions reducer：setRoundUsage ----------
let st = initialSessionState
st = sessionReducer(st, {
  type: 'create',
  makeActive: true,
  session: { id: 's1', title: 't', messages: [] },
})
st = sessionReducer(st, {
  type: 'appendMessage', sid: 's1',
  message: { id: 'm1', role: 'assistant', content: '', time: '', rounds: [{ round: 1, text: '', reasoning: '', live: false }] },
})
st = sessionReducer(st, { type: 'setRoundUsage', sid: 's1', messageId: 'm1', round: 1, usage: SAMPLE })
check('reducer/用量写进轮块', st.sessions.s1.messages[0].rounds[0].usage, SAMPLE)
const before = st
st = sessionReducer(st, { type: 'setRoundUsage', sid: 's1', messageId: 'm1', round: 1, usage: '' })
check('reducer/空 usage ⇒ 不动', st === before, true)

// ---------- 9. 历史回包：usage 进消息模型 ----------
const hm = historyMsg({ id: 7, role: 'assistant', text: 'x', at_ms: 0, rounds: [{ round: 3, text: 'y', reasoning: '', usage: SAMPLE }] })
check('历史/轮块带 usage', hm.rounds[0].usage, SAMPLE)
check('历史/轮号保留', hm.rounds[0].round, 3)

// ---------- 10. 静态契约（前端） ----------
// 🔴 2026-11-01：对话正文的渲染已搬到 components/shared/ConvTimeline.jsx（col/Conv.jsx 只剩壳）
//    ⇒ 契约对着**两份合起来**判（正向：实现搬哪儿都算；反向：任一份里出现都算违规）。
const conv = [
  readSrc('src/components/zone/col/Conv.jsx'),
  readSrc('src/components/shared/ConvTimeline.jsx'),
].join('\n')
const rctx = readSrc('src/components/zone/col/RoundCtx.jsx')
const chat = readSrc('src/app/useAppChat.js')
// 🔴 round 事件的处理已抽到 src/app/streamEvents.js（发起方与接管方共用一份）⇒ 契约跟着走。
const streamEvents = readSrc('src/app/streamEvents.js')
const appMsg = readSrc('src/lib/appMessages.js')
const blk = readSrc('src/lib/roundBlocks.js')
const sess = readSrc('src/lib/sessions.js')
checkTrue('契约/对话正文渲染 RoundCtx（带 usage + 轮号）',
  /<RoundCtx\s+usage=\{blk\.usage\}\s+round=\{blk\.round\}/.test(conv))
checkTrue('契约/对话正文引入 RoundCtx', /import RoundCtx from '(\.\/|\.\.\/zone\/col\/)RoundCtx'/.test(conv))
checkTrue('契约/RoundCtx 用 roundUsage.js', /from '\.\.\/\.\.\/\.\.\/lib\/roundUsage'/.test(rctx))
checkTrue('契约/RoundCtx 悬浮出面板（onMouseEnter）', /onMouseEnter=\{open\}/.test(rctx))
checkTrue('契约/RoundCtx 面板 fixed 定位（不被滚动容器裁掉）', /position:\s*fixed/.test(readSrc('src/styles/bands/shell_c.scss')))
checkTrue('契约/streamEvents 收 round 事件', /case 'round'/.test(streamEvents))
checkTrue('契约/streamEvents 派发 setRoundUsage', /type: 'setRoundUsage'/.test(streamEvents))
checkTrue('契约/streamEvents 只在 phase=end 且有 usage 时派发', /ev\.phase === 'end' && ev\.usage/.test(streamEvents))
checkTrue('契约/useAppChat 复用同一份流式事件处理', /createStreamRun/.test(chat))
checkTrue('契约/sessions reducer 有 setRoundUsage', /case 'setRoundUsage'/.test(sess))
checkTrue('契约/roundBlocks 有 setBlockUsage', /export function setBlockUsage/.test(blk))
checkTrue('契约/historyMsg 带 usage', /usage: r\.usage \|\| ''/.test(appMsg))

// ---------- 11. 静态契约（后端） ----------
const wire = readCpp('src/uipc/ui_event_wire.h')
const enc = readCpp('src/uipc/ui_event_encode.h')
const emitH = readCpp('src/midware/_util/uipc_emit.h')
const handler = readCpp('src/midware/chat/agent_event_handler.cpp')
const mstoreH = readCpp('src/midware/_util/midware_storage.h')
const mstore = readCpp('src/midware/_util/midware_storage_message.cpp')
const sstoreH = readCpp('src/midware/config/session_store.h')
const sstore = readCpp('src/midware/config/session_store.cpp')
const rstoreH = readCpp('src/midware/config/registry_store.h')
const rstore = readCpp('src/midware/config/registry_store.cpp')
const bridge = readCpp('src/midware/project/project_bridge_session.cpp')
checkTrue('契约/wire 有 usage 字段名', /kFUsage\s*=\s*"usage"/.test(wire))
checkTrue('契约/encodeRound 带 usage', /encodeRound\([\s\S]*?std::string_view usage = \{\}/.test(enc))
checkTrue('契约/encodeRound 只在非空时写 usage 字段', /if \(!usage\.empty\(\)\) ev\.obj\[kFUsage\]/.test(enc))
checkTrue('契约/EmitRound 带 usage 参数', /EmitRound\([\s\S]*?const std::string& usage = std::string\(\)/.test(emitH))
checkTrue('契约/轮结束事件带上 usage_json', /"end", r\.usage_json/.test(handler))
checkTrue('契约/轮号取 Round 快照的 round_id（RoundEnd 事件本身没带轮号）',
  /r\.round_id > 0 \? static_cast<int>\(r\.round_id\)/.test(handler))
checkTrue('契约/RoundTextRow 有 usage', /struct RoundTextRow \{[\s\S]*?std::string usage;/.test(mstoreH))
checkTrue('契约/Store 读轮次时透传 usage', /t\.usage = r\.usage;/.test(mstore))
checkTrue('契约/PageRound 有 usage', /struct PageRound \{[\s\S]*?std::string usage;/.test(sstoreH))
checkTrue('契约/loadPage 填 usage', /blk\.usage = t\.usage;/.test(sstore))
checkTrue('契约/HistoryRound 有 usage', /struct HistoryRound \{[\s\S]*?std::string usage;/.test(rstoreH))
checkTrue('契约/loadHistoryPage 透传 usage', /hr\.usage = std::move\(r\.usage\);/.test(rstore))
checkTrue('契约/历史回包 JSON 带 usage', /rb\.obj\["usage"\] = str\(r\.usage\);/.test(bridge))

console.log(`\n== selftest-roundusage: PASS ${passed} / FAIL ${failed} ==`)
process.exit(failed ? 1 : 0)

// 跑法（webui 目录下，与 selftest-roundblocks.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-roundusage.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/roundusage_selftest.bundle.mjs && node tmp/roundusage_selftest.bundle.mjs
//
// 需求（用户 2026-10-23）：把 roundlist.usage 的 JSON 列成表，算出「本轮上下文实际占比
//   ÷ 模型上下文」（分母取模型配置的 models.context_window），在对话区 r* 轮次标记上显示，
//   鼠标移上去动态列出上下文明细。
//
//   1) roundUsage.js 纯函数：解析 / 占比 / 数字格式化 / 明细表行
//   2) roundBlocks.setBlockUsage：把 usage 写到对应轮块（空串不动、无轮则建）
//   3) sessions.js reducer 的 setRoundUsage：实时轮的事件 → 轮块
//   4) appMessages.historyMsg：历史轮的 usage 随回包进消息模型
//   5) 静态契约（前端）：Conv 渲染 RoundCtx；RoundCtx 用 roundUsage.js；useAppChat 收 round 事件
//   6) 静态契约（后端）：uipc round 事件带 usage；历史链路 RoundTextRow→PageRound→HistoryRound→JSON
