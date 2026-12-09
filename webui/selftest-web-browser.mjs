// selftest-web-browser.mjs —— 辅助区「内置浏览器」页签的 URL 规范化 + 历史栈纯函数自检
// 覆盖：本地路径判定、file:// URL 生成、静态服务器 URL、地址栏输入归一、前进/后退历史、html 文件筛选、tab 状态合并。
// 纯函数、不碰 DOM/桥 ⇒ 无需 window 桩。

const {
  isLocalPath, toFileUrl, normalizeUrl, pushHistory, goBack, goForward, htmlEntries,
  resolveLocalPath, localFileUrl, resolveTarget,
  nextWebTabId, newWebTab, webTabIndex, webTabMenuItems, webTabIdsToClose,
  webTabsAfterClose, webTabLabel, mergeWebTabs, canAddWebTab, WEB_TAB_MAX,
} = await import('./src/lib/webBrowser.js')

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

console.log('=== 1 本地路径判定 ===')
check('盘符路径 C:\\a\\b', isLocalPath('C:\\a\\b'), true)
check('盘符路径 C:/a/b', isLocalPath('C:/a/b'), true)
check('UNC 路径 \\\\srv\\share', isLocalPath('\\\\srv\\share'), true)
check('POSIX 绝对路径 /a/b', isLocalPath('/a/b'), true)
check('显式相对 ./a', isLocalPath('./a'), true)
check('显式相对 ../a', isLocalPath('../a'), true)
check('网址不是本地路径', isLocalPath('https://example.com'), false)
check('裸域名不是本地路径', isLocalPath('example.com'), false)
check('空串不是本地路径', isLocalPath(''), false)

console.log('=== 2 本地路径 → file:// URL ===')
check('盘符路径', toFileUrl('C:\\a\\b.html'), 'file:///C:/a/b.html')
check('正斜杠盘符路径', toFileUrl('C:/a/b.html'), 'file:///C:/a/b.html')
check('POSIX 绝对路径', toFileUrl('/a/b.html'), 'file:///a/b.html')
check('UNC 路径', toFileUrl('\\\\srv\\share\\i.html'), 'file://srv/share/i.html')
check('相对路径按项目根解析', toFileUrl('dist/index.html', 'C:/proj'), 'file:///C:/proj/dist/index.html')
check('相对路径无项目根 ⇒ 空', toFileUrl('dist/index.html'), '')
check('空路径 ⇒ 空', toFileUrl(''), '')

console.log('=== 3 地址栏输入归一 ===')
check('带 https 原样', normalizeUrl('https://a.com/x'), 'https://a.com/x')
check('带 http 原样', normalizeUrl('http://a.com/x'), 'http://a.com/x')
check('file:// 原样', normalizeUrl('file:///C:/a.html'), 'file:///C:/a.html')
check('about: 原样', normalizeUrl('about:blank'), 'about:blank')
check('裸域名补 https', normalizeUrl('example.com'), 'https://example.com')
check('www. 补 https', normalizeUrl('www.example.com'), 'https://www.example.com')
check('本地路径 → file://', normalizeUrl('C:\\a\\b.html'), 'file:///C:/a/b.html')
check('相对路径按项目根 → file://', normalizeUrl('dist/index.html', 'C:/proj'), 'file:///C:/proj/dist/index.html')
check('含空格的短语 ⇒ 搜索', normalizeUrl('hello world').startsWith('https://www.bing.com/search?q='), true)
check('空输入 ⇒ 空', normalizeUrl(''), '')

console.log('=== 4 历史栈 ===')
let h = { list: [], index: -1 }
h = pushHistory(h, 'https://a.com')
check('首次打开 ⇒ 1 条', h, { list: ['https://a.com'], index: 0 })
h = pushHistory(h, 'https://b.com')
check('再打开 ⇒ 2 条', h, { list: ['https://a.com', 'https://b.com'], index: 1 })
h = pushHistory(h, 'https://a.com')
check('重开旧地址 ⇒ 截断前进历史后追加（浏览器语义）', h,
  { list: ['https://a.com', 'https://b.com', 'https://a.com'], index: 2 })
const same = pushHistory(h, 'https://a.com')
check('打开当前页 ⇒ 历史不变', same, h)
const b1 = goBack(h)
check('后退 ⇒ 上一条', b1.url, 'https://b.com')
check('后退后 index 前移', b1.hist.index, 1)
const b2 = goBack(b1.hist)
check('再后退 ⇒ 到头前一条', b2.url, 'https://a.com')
check('再后退 index = 0', b2.hist.index, 0)
const b3 = goBack(b2.hist)
check('已在第一条 ⇒ 空 url', b3.url, '')
const f1 = goForward(b1.hist)
check('前进 ⇒ 回下一条', f1.url, 'https://a.com')
const f2 = goForward(f1.hist)
check('已在最后 ⇒ 空 url', f2.url, '')

console.log('=== 5 本地路径 → 绝对路径 ===')
check('盘符路径原样', resolveLocalPath('C:\\a\\b.html', 'D:/proj'), 'C:\\a\\b.html')
check('POSIX 绝对路径原样', resolveLocalPath('/a/b.html', 'D:/proj'), '/a/b.html')
check('UNC 原样', resolveLocalPath('\\\\srv\\share\\i.html', 'D:/proj'), '\\\\srv\\share\\i.html')
check('相对路径按项目根拼', resolveLocalPath('dist/index.html', 'C:/proj'), 'C:/proj/dist/index.html')
check('根斜杠路径视为绝对路径（不拼项目根）', resolveLocalPath('/dist/index.html', 'C:/proj'), '/dist/index.html')
check('无项目根 ⇒ 原样', resolveLocalPath('dist/index.html'), 'dist/index.html')
check('空串 ⇒ 空', resolveLocalPath(''), '')

console.log('=== 6 本地文件 → 静态服务器 URL ===')
const srv = { port: 7788, token: 'tok123' }
check('有服务端 ⇒ 走 /static', localFileUrl('C:\\a\\b.html', srv),
  'http://127.0.0.1:7788/static?path=C%3A%5Ca%5Cb.html&token=tok123')
check('无服务端 ⇒ 退回 file://', localFileUrl('C:\\a\\b.html', null), 'file:///C:/a/b.html')
check('端口为 0 ⇒ 退回 file://', localFileUrl('C:\\a\\b.html', { port: 0, token: 't' }), 'file:///C:/a/b.html')
check('令牌为空 ⇒ 退回 file://', localFileUrl('C:\\a\\b.html', { port: 7788, token: '' }), 'file:///C:/a/b.html')
check('路径里的中文按 UTF-8 编码', localFileUrl('C:\\中文\\a.html', srv).includes('%E4%B8%AD%E6%96%87'), true)
check('空路径 ⇒ 空', localFileUrl('', srv), '')

console.log('=== 7 输入 → 目标地址（本地优先） ===')
check('本地路径 → 静态服务器', resolveTarget('C:\\a\\b.html', '', srv),
  'http://127.0.0.1:7788/static?path=C%3A%5Ca%5Cb.html&token=tok123')
check('相对本地路径 → 静态服务器', resolveTarget('dist/index.html', 'C:/proj', srv),
  'http://127.0.0.1:7788/static?path=C%3A%2Fproj%2Fdist%2Findex.html&token=tok123')
check('网址仍走网址规则', resolveTarget('example.com', '', srv), 'https://example.com')
check('http 原样', resolveTarget('http://a.com/x', '', srv), 'http://a.com/x')
check('file:// 原样', resolveTarget('file:///C:/a.html', '', srv), 'file:///C:/a.html')
check('空输入 ⇒ 空', resolveTarget('', '', srv), '')

console.log('=== 8 目录里的网页文件 ===')
const entries = [
  { n: 'index.html', d: false, s: 10 },
  { n: 'a.htm', d: false, s: 10 },
  { n: 'readme.md', d: false, s: 10 },
  { n: 'sub', d: true, s: 0 },
  { n: 'B.HTML', d: false, s: 10 },
]
check('只留 html/htm（不分大小写）', htmlEntries(entries).map((e) => e.n), ['index.html', 'a.htm', 'B.HTML'])
check('空数组 ⇒ 空', htmlEntries(null), [])

console.log('=== 9 网址 tab 的 id 与新建 ===')
check('空列表 ⇒ 第一个 id = 1', nextWebTabId([]), 1)
check('取最大 id + 1', nextWebTabId([{ id: 1 }, { id: 7 }]), 8)
check('非法列表 ⇒ 当空', nextWebTabId(null), 1)
check('新 tab 的 id 接着排', newWebTab([{ id: 1 }, { id: 2 }], 'https://a.com').id, 3)
check('新 tab 带地址', newWebTab([], 'https://a.com').url, 'https://a.com')
check('新 tab 的历史栈是空的', newWebTab([], '').hist, { list: [], index: -1 })
check('下标找 tab', webTabIndex([{ id: 1 }, { id: 2 }], 2), 1)
check('找不到 ⇒ -1', webTabIndex([{ id: 1 }], 9), -1)

console.log('=== 10 右键菜单项（无操作可做的项不出现）===')
const three = [{ id: 1 }, { id: 2 }, { id: 3 }]
check('最左的 tab ⇒ 没有「关闭左侧标签」',
  webTabMenuItems(three, 1).map((i) => i.key), ['right', 'others'])
check('中间的 tab ⇒ 左 + 右 + 其他都有',
  webTabMenuItems(three, 2).map((i) => i.key), ['right', 'left', 'others'])
check('最右的 tab ⇒ 没有「关闭右侧标签」',
  webTabMenuItems(three, 3).map((i) => i.key), ['left', 'others'])
check('只有一颗 tab ⇒ 菜单是空的', webTabMenuItems([{ id: 1 }], 1), [])
check('不存在的 tab ⇒ 菜单是空的', webTabMenuItems(three, 9), [])
check('菜单文案', webTabMenuItems(three, 2).map((i) => i.label),
  ['关闭右侧标签', '关闭左侧标签', '关闭其他标签'])

console.log('=== 11 右键批量关闭要关掉哪些 tab ===')
check('关闭右侧', webTabIdsToClose(three, 1, 'right'), [2, 3])
check('关闭左侧', webTabIdsToClose(three, 3, 'left'), [1, 2])
check('关闭其他', webTabIdsToClose(three, 2, 'others'), [1, 3])
check('未知动作 ⇒ 不关', webTabIdsToClose(three, 2, 'nope'), [])
check('最左的 tab 关闭左侧 ⇒ 空', webTabIdsToClose(three, 1, 'left'), [])

console.log('=== 12 关掉一批 tab 后激活项落到哪 ===')
check('关非激活的 ⇒ 激活不动',
  webTabsAfterClose(three, 2, [1]), { tabs: [{ id: 2 }, { id: 3 }], active: 2 })
check('关激活的 ⇒ 落到右邻',
  webTabsAfterClose(three, 1, [1]), { tabs: [{ id: 2 }, { id: 3 }], active: 2 })
check('关激活的且右邻也被关 ⇒ 顺延到更右',
  webTabsAfterClose(three, 1, [1, 2]), { tabs: [{ id: 3 }], active: 3 })
check('右边全关完 ⇒ 落到左边最近的',
  webTabsAfterClose(three, 3, [3, 2]), { tabs: [{ id: 1 }], active: 1 })
check('全关完 ⇒ active = 0',
  webTabsAfterClose(three, 1, [1, 2, 3]), { tabs: [], active: 0 })
check('关不存在的 ⇒ 原样',
  webTabsAfterClose(three, 2, [9]), { tabs: three, active: 2 })

console.log('=== 13 tab 显示名 ===')
check('有标题用标题', webTabLabel({ title: '某文档', url: 'https://a.com' }), '某文档')
check('没标题用地址', webTabLabel({ title: '', url: 'https://a.com' }), 'https://a.com')
check('都没有 ⇒ 新标签页', webTabLabel({}), '新标签页')

console.log('=== 14 后端 tab 状态合并（网页里的链接弹出来的新 tab）===')
const local1 = [{ id: 1, url: 'https://a.com', title: 'A', loading: false, canBack: false, canForward: false }]
check('后端新 tab（负数 id）⇒ 追加到列表末尾',
  mergeWebTabs(local1, [{ id: -1, url: 'https://b.com', title: 'B' }]).map((t) => t.id), [1, -1])
check('新 tab 带齐字段',
  mergeWebTabs([], [{ id: -1, url: 'https://b.com', title: 'B' }])[0],
  { id: -1, url: 'https://b.com', title: 'B', loading: false, canBack: false, canForward: false, hist: { list: [], index: -1 } })
check('已存在的 tab ⇒ 更新字段',
  mergeWebTabs(local1, [{ id: 1, url: 'https://a.com/x', title: 'A2', loading: true }])[0].title, 'A2')
check('后端还没拿到地址 ⇒ 保留前端的',
  mergeWebTabs(local1, [{ id: 1, url: '', title: '' }])[0].url, 'https://a.com')
check('🔴 只增不删：后端少了的 tab 不被删掉（关页签由前端发起）',
  mergeWebTabs([{ id: 1 }, { id: 2 }], [{ id: 1 }]).map((t) => t.id), [1, 2])
check('后端推空数组 ⇒ 原样', mergeWebTabs(local1, []), local1)
check('后端推空 ⇒ 原样', mergeWebTabs(local1, null), local1)
check('非法条目（没 id）⇒ 跳过', mergeWebTabs(local1, [null, {}, { id: '' }]).map((t) => t.id), [1])
check('字符串 id 也能对上', mergeWebTabs([{ id: 3 }], [{ id: '3', url: 'https://c.com' }])[0].url, 'https://c.com')
check('原数组不被改（纯函数）', (() => {
  const src = [{ id: 1 }]
  mergeWebTabs(src, [{ id: -1, url: 'https://b.com' }])
  return src.length
})(), 1)

console.log('=== 15 网址 tab 上限（页签条最多排两行 ⇒ 不允许超过 10 颗）===')
check('上限 = 10', WEB_TAB_MAX, 10)
check('还有空位 ⇒ 能开', canAddWebTab([{ id: 1 }]), true)
check('正好 10 颗 ⇒ 不能开', canAddWebTab(new Array(10).fill(0).map((_, i) => ({ id: i + 1 }))), false)
check('超过 10 颗 ⇒ 不能开', canAddWebTab(new Array(12).fill(0).map((_, i) => ({ id: i + 1 }))), false)
check('空列表 ⇒ 能开', canAddWebTab([]), true)
check('非法列表 ⇒ 当空（能开）', canAddWebTab(null), true)
check('自定义上限', canAddWebTab([{ id: 1 }, { id: 2 }], 2), false)
check('自定义上限（还差一个）', canAddWebTab([{ id: 1 }], 2), true)
check('上限非法 ⇒ 回落 10', canAddWebTab(new Array(10).fill(0).map((_, i) => ({ id: i + 1 })), 0), false)

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-aux-tabs.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-web-browser.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/webbrowser_selftest.bundle.mjs && node tmp/webbrowser_selftest.bundle.mjs
