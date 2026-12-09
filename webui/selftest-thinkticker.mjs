// selftest-thinkticker.mjs —— 思考块「满行跑马灯 + 动态/静态图标」自检
// 覆盖（用户需求：think 撑到满行、跑马灯、打字机、满行清空从左侧重来、
//        点击展开看动态 think、结束固定显示、最左静态/动态图标）：
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

globalThis.window = globalThis.window || {}

const { initTicker, tickerAppend, tickerReset, tickerReplay, tickerShown } =
  await import('./src/lib/thinkTicker.js')
// 🔴 轮块思考是**分块文本**（#2 起）⇒ 断言必须走 textOf() 读，不能直接拿对象比字符串。
const { textOf } = await import('./src/lib/chunkText.js')
const { appendBlock, ensureBlock, touchBlock } = await import('./src/lib/roundBlocks.js')

// 定位 webui 根：bundle 落在 webui/tmp/（→ 上级），或运行时 cwd 就是 webui。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'Conv.jsx'))) return c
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

console.log('=== 1 thinkTicker 纯函数：单行窗口推进 ===')
let t = initTicker()
check('初始窗口为空', tickerShown(t, 'abcdefgh'), '')
t = tickerAppend(t, 3)
check('打字机：追加 3 字', tickerShown(t, 'abcdefgh'), 'abc')
t = tickerAppend(t, 2)
check('继续追加', tickerShown(t, 'abcdefgh'), 'abcde')
t = tickerReset(t)
check('满行清空：行上内容清零', tickerShown(t, 'abcdefgh'), '')
t = tickerAppend(t, 2)
check('满行后从左侧重新开始（显示新到的一段）', tickerShown(t, 'abcdefgh'), 'fg')
check('窗口起点已推进', [t.winStart, t.winLen], [5, 2])
t = tickerReplay(4)
check('整段重放：回到全文开头', tickerShown(t, 'abcdefgh'), 'abcd')
check('重放后窗口', [t.winStart, t.winLen], [0, 4])
check('追加 0 字不动窗口', tickerAppend(t, 0), t)
check('非字符串文本不炸', tickerShown(t, undefined), '')

console.log('=== 2 roundBlocks：live 标记（谁在思考）===')
let blocks = appendBlock([], 1, 'reasoning', '想')
check('思考增量 ⇒ 该轮 live', blocks[0].live, true)
blocks = appendBlock(blocks, 1, 'text', '正文')
check('正文增量 ⇒ 该轮思考结束（固定显示）', blocks[0].live, false)
blocks = appendBlock(blocks, 2, 'reasoning', '想二')
check('新一轮思考 ⇒ live=true', blocks[1].live, true)
blocks = appendBlock(blocks, 3, 'reasoning', '想三')
check('同时只有最新一轮 live', blocks.map((b) => b.live), [false, false, true])
blocks = appendBlock(blocks, 3, 'text', '正文三')
check('该轮正文到达 ⇒ 全部结束', blocks.map((b) => b.live), [false, false, false])
check('新块默认 live=false', ensureBlock([], 9).hit.live, false)
check('思考内容不被正文覆盖', textOf(blocks[2].reasoning), '想三')
const touched = touchBlock(blocks, 3)
check('工具事件结束该轮 live（只有思考没有正文的轮）', touched[2].live, false)

console.log('=== 3 静态契约：满行 + 跑马灯 + 动态/静态图标 + 展开 ===')
// 🔴 2026-11-01：思考块的渲染已搬到 components/shared/ConvTimeline.jsx（col/Conv.jsx 只剩壳）
//    ⇒ 断言跟着真源走，行为不变。
const convSrc = readSrc(path.join('src', 'components', 'shared', 'ConvTimeline.jsx'))
checkTrue('对话正文用 thinkTicker 推进窗口', /from '\.\.\/\.\.\/lib\/thinkTicker'/.test(convSrc))
checkTrue('思考块有单行跑马灯容器 .think-l', /className="think-l"/.test(convSrc))
checkTrue('跑马灯内容挂在 .think-run', /className="think-run"/.test(convSrc))
checkTrue('动态图标用 spin（正在思考）', /name=\{live \? 'spin' : 'brain'\}/.test(convSrc))
checkTrue('静态图标用 brain（已结束）', /'spin' : 'brain'/.test(convSrc))
checkTrue('满行判定用 scrollWidth > clientWidth', /scrollWidth > line\.clientWidth/.test(convSrc))
// 🔴 #4 起「展开」不再是「一次性灌全文」⇒ 展开体改走 LongText（按页加，一页 8KB）。
//    断言跟着真源走：展开体必须**按页**挂思考，而不是直接 {text} 把 137KB 塞进 DOM。
checkTrue('展开体按页显示完整思考（走 LongText，不一次性灌全文）',
  /className="think-b">\s*<LongText text=\{text\}/.test(convSrc))
checkTrue('轮块把 live 传给思考块', /<ThinkingBlock text=\{think\} live=\{!!blk\.live\}/.test(convSrc))

const styleSrc = readSrc(path.join('src', 'styles', 'bands', 'shell_d.scss'))
checkTrue('样式：.think-h 撑到满行（flex + width:100%）', /\.think-h\s*\{[^}]*display:flex[^}]*width:100%/.test(styleSrc))
checkTrue('样式：.think-l 单行不换行 + 溢出隐藏', /\.think-l\s*\{[^}]*overflow:hidden[^}]*white-space:nowrap/.test(styleSrc))
checkTrue('样式：动态图标有旋转动画', /@keyframes think-spin/.test(styleSrc))
checkTrue('样式：.think-ic.live 挂动画', /\.think-ic\.live\s*\{[^}]*animation:think-spin/.test(styleSrc))

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

//
// 跑法（webui 目录下，两步；与 selftest-roundblocks.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-thinkticker.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/thinkticker_selftest.bundle.mjs && node tmp/thinkticker_selftest.bundle.mjs
//
//   1) lib/thinkTicker.js 纯函数：窗口推进 / 满行清空 / 整段重放 / 当前行文本
//   2) lib/roundBlocks.js：live 标记（思考增量 ⇒ 该轮 live；正文增量 ⇒ 结束；只有一轮 live）
//   3) 静态契约（Conv.jsx + shell_d.scss）：满行 flex 容器 / 跑马灯行 / 动态图标 / 展开体
