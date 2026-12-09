// selftest-filetabs.mjs —— aux「文件查看」子 tab 运算的纯函数自检
// 覆盖：打开文件（已在开只激活 / 否则追加）、**上限 10 且超限淘汰最早的一个**、关掉后激活项落到哪、显示名。

const {
  FILE_TAB_MAX, addFileTab, closeFileTab, fileTabLabel, nextFileTabId,
} = await import('./src/lib/fileTabs.js')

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

console.log('=== 1 基本开合 ===')
const one = addFileTab([], 'D:/p/a.md')
check('新文件开一个 tab', one.tabs.map((t) => t.path), ['D:/p/a.md'])
check('激活项 = 新 tab', one.active, 1)
check('没淘汰任何东西', one.evicted, '')
check('文件名取最后一段', one.tabs[0].name, 'a.md')
check('空路径 ⇒ 不开 tab', addFileTab([], '').tabs.length, 0)
check('id 从 1 开始', nextFileTabId([]), 1)
check('id 取现有最大 +1', nextFileTabId([{ id: 3 }, { id: 7 }]), 8)

console.log('=== 2 同一个文件不重复开 ===')
const again = addFileTab(one.tabs, 'D:/p/a.md')
check('已在开 ⇒ 数量不变', again.tabs.length, 1)
check('已在开 ⇒ 只激活', again.active, 1)

console.log('=== 3 上限 10：超了淘汰最早的 ===')
check('上限是 10', FILE_TAB_MAX, 10)
let tabs = []
for (let i = 1; i <= 10; i++) tabs = addFileTab(tabs, `D:/p/f${i}.md`).tabs
check('开到 10 个', tabs.length, 10)
const eleventh = addFileTab(tabs, 'D:/p/f11.md')
check('第 11 个 ⇒ 还是 10 个', eleventh.tabs.length, 10)
check('最早的那个被淘汰', eleventh.evicted, 'D:/p/f1.md')
check('列表里不再有 f1', eleventh.tabs.some((t) => t.path === 'D:/p/f1.md'), false)
check('新的排在最后', eleventh.tabs[9].path, 'D:/p/f11.md')
check('激活项 = 新开的', eleventh.active, 11)
const twelfth = addFileTab(eleventh.tabs, 'D:/p/f12.md')
check('再开一个 ⇒ 淘汰 f2', twelfth.evicted, 'D:/p/f2.md')
check('上限可传参', addFileTab([], 'D:/p/a.md', '', 2).tabs.length, 1)

console.log('=== 4 关掉子 tab 后激活项落哪 ===')
const three = [{ id: 1, path: 'a' }, { id: 2, path: 'b' }, { id: 3, path: 'c' }]
check('关非激活的 ⇒ 激活不动', closeFileTab(three, 2, 1), { tabs: [{ id: 2, path: 'b' }, { id: 3, path: 'c' }], active: 2 })
check('关激活的 ⇒ 落到右邻', closeFileTab(three, 1, 1), { tabs: [{ id: 2, path: 'b' }, { id: 3, path: 'c' }], active: 2 })
check('关激活的且右邻也没了 ⇒ 落左边', closeFileTab(three, 3, 3), { tabs: [{ id: 1, path: 'a' }, { id: 2, path: 'b' }], active: 2 })
check('全关完 ⇒ active = 0', closeFileTab([{ id: 1, path: 'a' }], 1, 1), { tabs: [], active: 0 })
check('关不存在的 ⇒ 原样', closeFileTab(three, 2, 9), { tabs: three, active: 2 })

console.log('=== 5 显示名 ===')
check('用文件名', fileTabLabel({ id: 1, path: 'D:/p/doc/a.md', name: 'a.md' }), 'doc/a.md')
check('根目录下就是文件名', fileTabLabel({ id: 1, path: 'D:/a.md', name: 'a.md' }), 'a.md')
check('没名字就按路径取（带一层目录便于区分同名文件）', fileTabLabel({ id: 1, path: 'D:/p/b.txt' }), 'p/b.txt')

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-web-browser.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-filetabs.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/filetabs.bundle.mjs && node tmp/filetabs.bundle.mjs
