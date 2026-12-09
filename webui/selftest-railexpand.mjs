// selftest-railexpand.mjs —— 左栏项目组「展开/收缩记忆」的纯函数自检
//
// 覆盖：
globalThis.window = {
  addEventListener() {}, removeEventListener() {},
  onCppEvent: null, onCppResult: null,
}
//
// 🔴 railExpand.js → uiconfig.js → bridge.js 在**模块顶层**就写 `window.onCppEvent` /
//    `window.onCppResult`，Node 里没有 window ⇒ 必须先塞最小 window 桩再 import
//    （与 selftest-settings.mjs 同一手法）。

const {
  parseRailExpanded, serializeRailExpanded, isRailGroupOpen, RAIL_EXPANDED_KEY,
} = await import('./src/lib/railExpand.js')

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

console.log('=== 1 解析：坏数据降级不编数 ===')
check('正常 JSON', parseRailExpanded('{"0":false,"12":true}'), { 0: false, 12: true })
check('空串 ⇒ 空对象', parseRailExpanded(''), {})
check('空白 ⇒ 空对象', parseRailExpanded('   '), {})
check('坏 JSON ⇒ 空对象', parseRailExpanded('{oops'), {})
check('非字符串 ⇒ 空对象', parseRailExpanded(null), {})
check('数字 ⇒ 空对象', parseRailExpanded(42), {})
check('数组 ⇒ 空对象', parseRailExpanded('[1,2]'), {})
check('值不是布尔 ⇒ 忽略该键', parseRailExpanded('{"0":1,"12":true}'), { 12: true })
check('键不是整数 ⇒ 忽略', parseRailExpanded('{"abc":true,"12":true}'), { 12: true })
check('null 值 ⇒ 忽略', parseRailExpanded('{"0":null}'), {})

console.log('=== 2 序列化：稳定 + 丢非法项 ===')
check('键按数值排序', serializeRailExpanded({ 12: true, 0: false, 3: true }), '{"0":false,"3":true,"12":true}')
check('非布尔值丢弃', serializeRailExpanded({ 0: 'yes', 1: true }), '{"1":true}')
check('非整数键丢弃', serializeRailExpanded({ abc: true, 2: false }), '{"2":false}')
check('空 map ⇒ 空串', serializeRailExpanded({}), '')
check('null ⇒ 空串', serializeRailExpanded(null), '')

console.log('=== 3 展开判定：显式记忆优先，否则默认规则 ===')
const ov = { 0: true, 12: false }
check('有记忆 ⇒ 用记忆（展开）', isRailGroupOpen(ov, 0, false), true)
check('有记忆 ⇒ 用记忆（折叠）', isRailGroupOpen(ov, 12, true), false)
check('无记忆 ⇒ 单项目默认展开', isRailGroupOpen(ov, 7, true), true)
check('无记忆 ⇒ 多项目默认折叠', isRailGroupOpen(ov, 7, false), false)
check('无 overrides ⇒ 走默认', isRailGroupOpen(null, 7, true), true)
check('显式 false 不被默认值覆盖', isRailGroupOpen({ 7: false }, 7, true), false)
check('显式 true 不被默认值覆盖', isRailGroupOpen({ 7: true }, 7, false), true)

console.log('=== 4 往返 + 键名契约 ===')
const m = { 0: false, 5: true, 12: true }
check('parse(serialize(m)) === m', parseRailExpanded(serializeRailExpanded(m)), m)
check('配置键名与后端一致', RAIL_EXPANDED_KEY, 'ui.rail_expanded')

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-toollog.mjs 同款 —— 打包器解决「package.json 无
// type:module + src 里 import 不带扩展名」两件事，且与真实构建同口径）：
//   ./node_modules/.bin/esbuild selftest-railexpand.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/railexpand_selftest.bundle.mjs && node tmp/railexpand_selftest.bundle.mjs
//
//   1) 解析：正常 JSON / 空串 / 坏 JSON / 非对象 / 数组 / 值不是布尔 / 键不是整数
//   2) 序列化：键排序稳定 / 丢非法项 / 空 map ⇒ 空串
//   3) 展开判定：显式记忆优先于默认规则；没记忆走默认（单项目展开、多项目折叠、inbox 折叠）
//   4) 端到端往返：parse(serialize(m)) === m
