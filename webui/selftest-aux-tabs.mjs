// selftest-aux-tabs.mjs —— 辅助区（AuxPane）页签开关纯函数自检
// 覆盖：默认值常量、openAuxTab、closeAuxTab、toggleAuxTab（轨道启动器的开关语义）、开关往返。
// 纯函数、无需 window 桩。

const {
  AUX_TOOLS, AUX_DEFAULT_TOOL, AUX_DEFAULT_OPEN, AUX_LAUNCHERS, AUX_TAB_META,
  openAuxTab, closeAuxTab, toggleAuxTab,
} = await import('./src/lib/auxTools.js')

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

console.log('=== 1 默认值常量 ===')
check('默认页签 = 任务步骤', AUX_DEFAULT_TOOL, 'steps')
check('默认只开「任务步骤」一颗', AUX_DEFAULT_OPEN, ['steps'])
check('页签全集 7 颗', AUX_TOOLS, ['browser', 'steps', 'feed', 'alert', 'download', 'web', 'fileview'])
check('启动器 7 颗（含任务步骤 + 内置浏览器 + 文件查看）', AUX_LAUNCHERS,
  ['browser', 'steps', 'feed', 'alert', 'download', 'web', 'fileview'])
check('每个页签都有图标元信息', AUX_TOOLS.every((t) => !!AUX_TAB_META[t] && !!AUX_TAB_META[t].icon), true)
check('每个页签都有可见文案', AUX_TOOLS.every((t) => !!AUX_TAB_META[t].label), true)
check('每个页签都有无障碍标签', AUX_TOOLS.every((t) => !!AUX_TAB_META[t].aria), true)

console.log('=== 2 openAuxTab ===')
check('未开的页签 ⇒ 追加到末尾并激活',
  openAuxTab(['steps'], 'steps', 'alert'), { tabs: ['steps', 'alert'], active: 'alert' })
check('已开的页签 ⇒ 只切激活态（不重复、不换位置）',
  openAuxTab(['steps', 'alert'], 'steps', 'alert'), { tabs: ['steps', 'alert'], active: 'alert' })
check('空页签条 ⇒ 直接挂上',
  openAuxTab([], null, 'download'), { tabs: ['download'], active: 'download' })
check('非法 tabs ⇒ 当空数组处理',
  openAuxTab(null, null, 'feed'), { tabs: ['feed'], active: 'feed' })
check('打开不改原数组（纯函数）', (() => {
  const tabs = ['steps']
  openAuxTab(tabs, 'steps', 'alert')
  return tabs
})(), ['steps'])

console.log('=== 3 closeAuxTab ===')
check('关非激活页签 ⇒ 激活页签不动',
  closeAuxTab(['steps', 'alert'], 'steps', 'alert'), { tabs: ['steps'], active: 'steps' })
check('关激活页签 ⇒ 激活右邻',
  closeAuxTab(['steps', 'alert', 'feed'], 'steps', 'steps'), { tabs: ['alert', 'feed'], active: 'alert' })
check('关激活页签（右邻不存在）⇒ 激活最后一个',
  closeAuxTab(['steps', 'alert'], 'steps', 'steps'), { tabs: ['alert'], active: 'alert' })
check('关最后一颗 ⇒ active = null（辅助区应收起）',
  closeAuxTab(['steps'], 'steps', 'steps'), { tabs: [], active: null })
check('关不存在的页签 ⇒ 原样返回',
  closeAuxTab(['steps'], 'steps', 'download'), { tabs: ['steps'], active: 'steps' })
check('空页签条 ⇒ 原样返回',
  closeAuxTab([], null, 'steps'), { tabs: [], active: null })
check('非法 tabs ⇒ 当空数组处理',
  closeAuxTab(null, null, 'steps'), { tabs: [], active: null })

console.log('=== 4 开关往返 ===')
check('开 → 关 ⇒ 回到原状',
  (() => {
    const opened = openAuxTab(AUX_DEFAULT_OPEN, AUX_DEFAULT_TOOL, 'feed')
    const closed = closeAuxTab(opened.tabs, opened.active, 'feed')
    return closed
  })(), { tabs: ['steps'], active: 'steps' })

console.log('=== 5 toggleAuxTab（轨道启动器的开关语义）===')
check('没开的页签 ⇒ 打开并激活',
  toggleAuxTab(['steps'], 'steps', 'web'), { tabs: ['steps', 'web'], active: 'web' })
check('已开的页签 ⇒ 关掉它（激活页签）',
  toggleAuxTab(['steps', 'web'], 'web', 'web'), { tabs: ['steps'], active: 'steps' })
check('已开但**非激活**的页签 ⇒ 也关掉它（激活页签不动）',
  toggleAuxTab(['steps', 'web'], 'web', 'steps'), { tabs: ['web'], active: 'web' })
check('关掉最后一颗 ⇒ active = null（辅助区应收起）',
  toggleAuxTab(['steps'], 'steps', 'steps'), { tabs: [], active: null })
check('空页签条 ⇒ 直接挂上',
  toggleAuxTab([], null, 'steps'), { tabs: ['steps'], active: 'steps' })
check('非法 tabs ⇒ 当空数组处理',
  toggleAuxTab(null, null, 'alert'), { tabs: ['alert'], active: 'alert' })
check('开→关→开 ⇒ 回到同样的集合',
  (() => {
    const a = toggleAuxTab(['steps'], 'steps', 'web')
    const b = toggleAuxTab(a.tabs, a.active, 'web')
    const c = toggleAuxTab(b.tabs, b.active, 'web')
    return c
  })(), { tabs: ['steps', 'web'], active: 'web' })
check('不改原数组（纯函数）', (() => {
  const tabs = ['steps']
  toggleAuxTab(tabs, 'steps', 'web')
  return tabs
})(), ['steps'])

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-railexpand.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-aux-tabs.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/auxtabs_selftest.bundle.mjs && node tmp/auxtabs_selftest.bundle.mjs
