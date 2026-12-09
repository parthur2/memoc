// selftest-toolcall.mjs — 工具调用文本切分的纯函数自检
//
// 覆盖（形态取自库里的真实数据 —— workspace/2/project.db 的 messagelist 表）：
const { splitToolCalls, stripToolCalls, toolBlockTitle, TOOL_OPEN, TOOL_CLOSE } =
  await import('./src/lib/toolCallText.js')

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
    console.log(`FAIL  ${name}  实际 ${a} / 期望 ${e}`)
  }
}

const OPEN = TOOL_OPEN
const CLOSE = TOOL_CLOSE
// ⚠ 下面各用例里的标签一律用 OPEN/CLOSE 拼接，**不要手打**：
//   文档与库里都是 ASCII 的 `<tool_call>`（src/agent/core/executor.cpp
//   的工具提示词即如此），但从截图/文档里复制很容易粘进零宽空格（U+200B），
//   肉眼完全看不出来，却会让字符串比较永远不相等。

// ── 1) 裸标签：库里 b55eeaed 会话的真实形态（正文 + 一个 function） ──
{
  const text = '我来执行文件读写测试。' + OPEN + '\n<function=file_write>\n  <parameter=path>test.txt</parameter>\n</function>\n' + CLOSE
  const segs = splitToolCalls(text)
  check('裸标签：段数', segs.length, 2)
  check('裸标签：首段是正文', segs[0].kind, 'text')
  check('裸标签：正文内容不含标签', segs[0].text.includes('<tool_call>'), false)
  check('裸标签：次段是工具', segs[1].kind, 'tool')
  check('裸标签：工具名提取', segs[1].names, ['file_write'])
  check('裸标签：原文完整保留', text.replace(segs[0].text, '') === segs[1].text, true)
}

// ── 2) 裸标签：多个 function ──
{
  const text = '做两件事。' + OPEN + '\n<function=file_write>\n</function>\n<function=shell>\n</function>\n' + CLOSE
  const segs = splitToolCalls(text)
  check('多 function：工具名', segs[1].names, ['file_write', 'shell'])
  check('多 function：折叠头标题', toolBlockTitle(segs[1].names), '工具调用 · file_write +1')
}

// ── 3) 多个裸标签块（连续两轮） ──
{
  const text = '先写。' + OPEN + '\n<function=file_write>\n</function>\n' + CLOSE + '再读。' + OPEN + '\n<function=file_read>\n</function>\n' + CLOSE
  const segs = splitToolCalls(text)
  check('两块：段数', segs.length, 4)
  check('两块：两个工具段', segs.filter((s) => s.kind === 'tool').length, 2)
  check('两块：中间正文保留', segs[2].text, '再读。')
}

// ── 4) 围栏形态 ──
{
  const text = '正文。\n```tool_call\n' + OPEN + '\n<function=shell>\n  <parameter=command>dir</parameter>\n</function>\n' + CLOSE + '\n```\n后记。'
  const segs = splitToolCalls(text)
  check('围栏：段数', segs.length, 3)
  check('围栏：工具名', segs[1].names, ['shell'])
  check('围栏：原文含收尾围栏', segs[1].text.trimEnd().endsWith('```'), true)
  check('围栏：尾段正文', segs[2].text, '\n后记。')
}

// ── 5) 半截（无闭合标签）→ 吞到文末，内容不丢 ──
{
  const text = '开始\n' + OPEN + '\n<function=file_write>\n  <parameter=path>a.txt'
  const segs = splitToolCalls(text)
  check('半截：段数', segs.length, 2)
  check('半截：吞到文末', segs[1].text, text.slice(text.indexOf(OPEN)))
}

// ── 6) **不误伤**：库里的内联代码（实测 id=2/4） ──
{
  const text = '第一行是：`// apps/tui/command.h —— Slash 命令表`'
  const segs = splitToolCalls(text)
  check('内联代码：单段透传', segs.length, 1)
  check('内联代码：kind', segs[0].kind, 'text')
  check('内联代码：原文一致', segs[0].text, text)
}

// ── 7) **不误伤**：普通代码块（非 tool_call 围栏） ──
{
  const text = '看这段：\n```js\nconst a = 1\n```\n完了。'
  const segs = splitToolCalls(text)
  check('普通代码块：单段透传', segs.length, 1)
  check('普通代码块：原文一致', segs[0].text, text)
}

// ── 8) 纯正文 / 空串 ──
{
  check('纯正文：单段', splitToolCalls('你好').length, 1)
  check('空串：单段空文本', splitToolCalls(''), [{ kind: 'text', text: '' }])
  check('null 安全', splitToolCalls(null), [{ kind: 'text', text: '' }])
  check('undefined 安全', splitToolCalls(undefined), [{ kind: 'text', text: '' }])
}

// ── 9) stripToolCalls ──
{
  const text = '正文。' + OPEN + '\n<function=file_write>\n</function>\n' + CLOSE + '尾。'
  check('strip：只剩正文', stripToolCalls(text), '正文。尾。')
  check('strip：纯工具消息 → 空串', stripToolCalls(OPEN + '<function=x></function>' + CLOSE), '')
  check('strip：无标签原样', stripToolCalls('普通文本'), '普通文本')
  check('strip：null 安全', stripToolCalls(null), '')
}

// ── 10) 标签跟在正文后同一行（库里真形态：正文。tool_call）→ **必须**折叠 ──
{
  const text = '我来执行文件读写测试。<tool_call>\n<function=file_write>\n</function>\ntool_calls'
  const segs = splitToolCalls(text)
  check('同��标签：段数', segs.length, 2)
  check('同行标签：首段只有正文', segs[0].text, '我来执行文件读写测试。')
  check('同行标签：工具名', segs[1].names, ['file_write'])
}

// ── 11) toolBlockTitle ──
{
  check('标题：单名', toolBlockTitle(['file_write']), '工具调用 · file_write')
  check('标题：多名', toolBlockTitle(['a', 'b', 'c']), '工具调用 · a +2')
  check('标题：无名', toolBlockTitle([]), '工具调用')
  check('标题：undefined', toolBlockTitle(undefined), '工具调用')
}

console.log(`\n=== summary: ${passed}/${passed + failed} passed, ${failed} failed ===`)
if (failed > 0) process.exit(1)
// 跑法（webui 目录下，两步；与 selftest-toollog.mjs 同款 —— 打包器解决
// 「package.json 无 type:module + src 里 import 不带扩展名」）：
//   ./node_modules/.bin/esbuild selftest-toolcall.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/toolcall_selftest.bundle.mjs && node tmp/toolcall_selftest.bundle.mjs
//
//   1) 裸 <tool_call> … </tool_call>（库里真形态：正文 + 标签，单/多 function）
//   2) 带围栏的形态（```tool_call … ```）
//   3) 半截（只吐开标签，流式/截断）→ 吞到文末，不丢后面的内容
//   4) **不误伤**内联代码（一行里的 `code` 与普通 ```js 代码块原样透传）
//   5) stripToolCalls / toolBlockTitle 的口径
