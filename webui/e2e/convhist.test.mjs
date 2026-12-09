// convhist.test.mjs —— 「对话历史索引条」（对话区左缘：常驻 25px 横向刻度）静态契约测试
//
// 需求（用户 2026-10-21，三轮澄清后的最终形态）：
import fs from 'fs'
import path from 'path'
import { fileURLToPath } from 'url'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else { fail++; failures.push(name + (detail ? ' — ' + detail : '')); console.log('  FAIL  ' + name + (detail ? ' — ' + detail : '')) }
}

const read = (rel) => fs.readFileSync(path.join(webuiRoot, rel), 'utf8')

const comp = read('src/components/zone/col/ConvHistory.jsx')
const conv = read('src/components/zone/col/Conv.jsx')
// 🔴 2026-11-01：消息根元素（data-msg-key / data-msg-role）的渲染已搬到
//    components/shared/ConvTimeline.jsx（col/Conv.jsx 只剩壳与跳转逻辑）⇒ 断言跟着真源走。
const timeline = read('src/components/shared/ConvTimeline.jsx')
const scss = read('src/styles/bands/shell_a.scss')
const scssC = read('src/styles/bands/shell_c.scss')

//   ④ 条内刻度 = **用户发送**的消息（不要 LLM 的信息）；
// ---- 组件：存在、类名、只列用户消息、条目是横杠（无文字）、点击回调 ----
check('组件/ConvHistory.jsx 存在', comp.length > 0)
check('组件/类名 .conv-hist', /className="conv-hist"/.test(comp))
check('组件/条目 .conv-hist-item', /className=\{`conv-hist-item/.test(comp))
check('组件/只列用户发送的消息（role === user）', /m\.role === 'user'/.test(comp))
check('组件/条目是横杠刻度（不再有 2 字文字标签）', !/text\.slice\(0, 2\)/.test(comp))
check('组件/条目保留 title + aria-label（悬停/读屏知道是哪条）',
  /title=\{text\.slice\(0, 120\)\}/.test(comp) && /aria-label=\{text\.slice\(0, 60\)\}/.test(comp))
check('组件/点击回调 onJump(m.id)', /onClick=\{\(\) => onJump && onJump\(m\.id\)\}/.test(comp))
check('组件/当前项高亮（activeKey）', /m\.id === activeKey/.test(comp))
check('组件/条目带 data-hist-key（条内定位高亮项）', /data-hist-key=\{m\.id\}/.test(comp))
check('组件/高亮项滚入条内可见（只动条自己的 scrollTop）',
  /querySelector\(`\[data-hist-key="\$\{activeKey\}"\]`\)/.test(comp)
  && /scrollTo\(\{ top: Math\.max\(0, top\)/.test(comp))

//   ⑥ 点击刻度 ⇒ 对话历史**滚动到那条消息**显示；
// ---- 挂载与跳转链路 ----
check('挂载点/Conv.jsx 引入了 ConvHistory', /import ConvHistory from '\.\/ConvHistory'/.test(conv))
check('挂载点/Conv.jsx 渲染了 <ConvHistory />', /<ConvHistory /.test(conv))
check('挂载点/传了 messages / activeKey / onJump',
  /<ConvHistory[^>]*messages=\{messages\}/.test(conv)
  && /<ConvHistory[^>]*activeKey=\{activeKey\}/.test(conv)
  && /<ConvHistory[^>]*onJump=\{jumpToMessage\}/.test(conv))
check('跳转/消息根元素带 data-msg-key', /data-msg-key=\{m\.id\}/.test(timeline))
check('跳转/消息根元素带 data-msg-role（区分 user / assistant）', /data-msg-role=\{m\.role\}/.test(timeline))
check('跳转/用 scrollIntoView 滚到落点', /scrollIntoView\(\{ behavior: 'smooth', block: 'start' \}\)/.test(conv))
check('跳转/落点有闪烁提示（msg-flash）', /classList\.add\('msg-flash'\)/.test(conv))
check('当前项/滚动时算出视口第一条消息', /currentKeyOf/.test(conv))
check('当前项/只算用户消息（索引条只列 user 行）',
  /querySelectorAll\('\[data-msg-key\]\[data-msg-role="user"\]'\)/.test(conv))

//   ① 竖条**不允许隐藏** —— 常驻；
//   ② 宽度 25px；
//   ③ **没有边框、没有特殊设定的背景色**；
//   ⑦ 条内刻度整列**竖向居中**（不要顶在最上面）。
// ---- 样式：25px / 常驻 / 无边框 / 无背景 / 竖向居中 ----
const histBlock = (scss.match(/\.conv-hist \{[\s\S]*?\n\}/) || [''])[0]
const itemBlock = (scss.match(/\.conv-hist-item \{[\s\S]*?\n\}/) || [''])[0]
const beforeBlock = (scss.match(/\.conv-hist-item::before \{[\s\S]*?\n\}/) || [''])[0]
check('样式/宽度 = 25px', /width:\s*25px/.test(histBlock))
check('样式/常驻不隐藏（无 display:none / visibility:hidden / 折叠类）',
  !/display:\s*none/.test(histBlock) && !/visibility:\s*hidden/.test(histBlock))
check('样式/绝对定位 + 撑满高度（top:0 + bottom:0）',
  /position:\s*absolute/.test(histBlock) && /top:\s*0/.test(histBlock) && /bottom:\s*0/.test(histBlock))
check('样式/无边框（.conv-hist 不含 border）', !/\bborder\b/.test(histBlock))
check('样式/无特殊背景色（条目 background:none 且不含自定义背景）',
  /background:\s*none/.test(itemBlock) && !/background:\s*(var\(|#[0-9a-fA-F])/.test(itemBlock))
// 条内刻度**竖向居中**（用户要求「竖向居中，不要在最上面」）：
//   用「首尾 auto 外边距」实现（flex justify-content 居中在内容溢出时会裁掉顶部）。
check('样式/条内刻度竖向居中（flex 纵向 + 首尾 auto 外边距）',
  /display:\s*flex/.test(histBlock) && /flex-direction:\s*column/.test(histBlock)
  && /conv-hist-item:first-child\s*\{[^}]*margin-top:\s*auto/.test(scss)
  && /conv-hist-item:last-child\s*\{[^}]*margin-bottom:\s*auto/.test(scss))
check('样式/刻度在槽里水平居中 + 有间距（align-items:center + gap）',
  /align-items:\s*center/.test(histBlock) && /gap:\s*\d+px/.test(histBlock))
check('样式/条目不被压扁（flex:0 0 auto）', /flex:\s*0\s+0\s+auto/.test(itemBlock))
// ⚠ `border:0` 是「去掉按钮默认边框」= 无边框，**不能**用"含 border 关键字"来判（会假红）。
const itemBorders = itemBlock.match(/border[^:]*:\s*[^;]+/g) || []
check('样式/条目无边框（只允许 border:0 / none）',
  itemBorders.length > 0 && itemBorders.every((b) => /:\s*(0|none)\s*$/.test(b.trim())),
  itemBorders.join(' | '))

//   ⑤ 刻度用**横杠**代替文字：默认 18px，hover 平滑渐变到 25px，
//      **紧邻的上下两条** 22px；
// ---- 刻度（横杠）的三层宽度：默认 18 / 邻居 22 / hover 25 ----
check('样式/刻度默认宽 = 18px', /width:\s*18px/.test(beforeBlock))
check('样式/hover 刻度宽 = 25px',
  /\.conv-hist-item:hover::before\s*\{[^}]*width:\s*25px/.test(scss))
check('样式/紧邻上下两条 = 22px',
  /\.conv-hist-item:hover \+ \.conv-hist-item::before/.test(scss)
  && /:has\(\+ \.conv-hist-item:hover\)::before/.test(scss)
  && /width:\s*22px/.test(scss))
// 过渡要平滑：刻度宽度带缓动曲线 + 时长不短于 .15s
const beforeTransition = (beforeBlock.match(/transition:([^;]+)/) || [''])[1]
const transDur = parseFloat((beforeTransition.match(/width\s*\.(\d+)s/) || [0, '0'])[1])
check('样式/过渡平滑（刻度宽度带缓动曲线 + 时长 ≥ .15s）',
  /width/.test(beforeTransition) && /cubic-bezier/.test(beforeTransition) && transDur >= 0.15,
  beforeTransition.replace(/\s+/g, ' '))
// 刻度只有几 px 高 ⇒ 按钮本体必须是更大的透明命中区（否则点不中）
const hitH = parseFloat((itemBlock.match(/height:\s*(\d+)px/) || [0, '0'])[1])
check('样式/命中区够大（按钮高度 ≥ 10px，刻度另画）', hitH >= 10, 'height=%spx' % hitH)

// 上一版「悬停横向展开成横条」已被用户推翻 ⇒ 防它被加回来
check('样式/不再有容器级悬停展开（无 .conv-hist:hover 改 width）',
  !/\.conv-hist:hover[\s\S]{0,200}?width:\s*\d+px/.test(scss))
check('样式/不再有 .conv-hist-bar / .conv-hist-tag（旧把手结构）',
  !/conv-hist-bar|conv-hist-tag/.test(scss + comp))

// 另外锁**对话历史正文列宽**：.wrap = 950px，且与底部输入框 .cbox 同宽
//   （两处分片各写一个 max-width ⇒ 只改一边会左右不对齐）。
// ---- 对话历史正文列宽（.wrap）：950px，且与底部输入框（.cbox）同宽 ----
//   宽度散在两个分片里（.wrap 在 shell_a / .cbox 在 shell_c）⇒ 只改一边会出现
//   「消息列 950px、输入框还是 660px」的左右不对齐 ⇒ 这里锁两处都必须 950px。
const wrapBlock = (scss.match(/\.wrap \{[\s\S]*?\n\}/) || [''])[0]
const cboxBlock = (scssC.match(/\.cbox \{[\s\S]*?\n\}/) || [''])[0]
const wrapMax = (wrapBlock.match(/max-width:\s*(\d+)px/) || [0, '0'])[1]
const cboxMax = (cboxBlock.match(/max-width:\s*(\d+)px/) || [0, '0'])[1]
check('样式/对话历史正文列 .wrap 最大宽 = 950px', wrapMax === '950', 'max-width=%spx' % wrapMax)
check('样式/输入框 .cbox 与 .wrap 同宽（左右对齐，不一宽一窄）',
  cboxMax === wrapMax, 'cbox=%spx / wrap=%spx' % (cboxMax, wrapMax))

console.log(`\n== convhist.test: PASS ${pass} / FAIL ${fail} ==`)
if (fail) { console.log('失败项:'); failures.forEach(f => console.log('  - ' + f)) }
process.exit(fail ? 1 : 0)

//
// 分层定位：
//   · 本文件（L2，纯 Node）—— 锁**源码契约**：组件/样式/挂载/跳转链路的关键写法在不在。
//   · test/scripts/verify_convhist.py（L3，沙箱 + 真 CEF + CDP + 真实库快照）—— 锁**真实行为**：
//     条宽真的是 25px、刻度真的只对应用户消息、hover 真的渐变到 25px、邻居真的 22px、
//     点击真的把对话区滚到那条消息。静态契约查不出这些 ⇒ 两层都要有。
//
// 用法：在 webui/ 下 `node e2e/convhist.test.mjs`
