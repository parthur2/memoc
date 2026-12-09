// vlist-core.test.mjs —— 虚拟列表**内核数学**的纯函数契约（纯 Node，不需要浏览器/vite）
// 锁的是「高度表 → 偏移表 → 视口窗口」这套算术：算错 ⇒ 滚动位置漂、窗口错位。
// 跑法：cd webui && node e2e/vlist-core.test.mjs；场景清单见 test/index.md
import { readFileSync } from 'fs'
import { fileURLToPath, pathToFileURL } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const vlistSrc = readFileSync(path.join(here, '..', 'src', 'lib', 'vlist.js'), 'utf8')

// vlist.js 是纯函数模块（无 import）⇒ 可以直接在 node 里跑（与 chunktext 同一手法）。
const mod = await import(pathToFileURL(path.join(here, '..', 'src', 'lib', 'vlist.js')).href)
const { buildOffsets, averageHeight, indexAt, visibleRange, rangeCount, diffObserved, heightsStale,
  DEFAULT_ITEM_H, OVERSCAN } = mod

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++; failures.push(name + (detail ? ' — ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? ' — ' + detail : ''))
  }
}

// T1：偏移表 —— 实测高度用实测值，没量过的用估高；末位 = 总高。
function checkOffsets() {
  const off = buildOffsets([100, 0, 200], 50)
  check('偏移表长度 = 条数 + 1', off.length === 4, 'len=' + off.length)
  check('首条顶 = 0', off[0] === 0)
  check('未测量的用估高（50）', off[2] === 150, 'off[2]=' + off[2])
  check('实测高度按实测值算', off[3] === 350, 'off[3]=' + off[3])
  check('末位 = 总高', off[3] === off[2] + 200)
  const empty = buildOffsets([], 50)
  check('空列表 ⇒ 偏移表 = [0]', empty.length === 1 && empty[0] === 0)
}

// T2：平均高度 —— 只算量过的；没量过的不算。
function checkAverage() {
  check('全空 ⇒ 0', averageHeight([0, 0, 0]) === 0)
  check('只算量过的', Math.abs(averageHeight([100, 0, 300]) - 200) < 1e-9,
    'avg=' + averageHeight([100, 0, 300]))
}

// T3：indexAt —— 视口顶落在哪一条上。
function checkIndexAt() {
  const off = buildOffsets([100, 100, 100, 100], 100)
  check('top=0 ⇒ 第一条', indexAt(off, 0) === 0)
  check('top=1 ⇒ 第一条', indexAt(off, 1) === 0)
  check('top=100 ⇒ 第二条（第一条的底刚过顶）', indexAt(off, 100) === 1, 'i=' + indexAt(off, 100))
  check('top=250 ⇒ 第三条', indexAt(off, 250) === 2, 'i=' + indexAt(off, 250))
  check('top 超过总高 ⇒ 落在最后一条', indexAt(off, 99999) === 3, 'i=' + indexAt(off, 99999))
}

// T4：visibleRange —— 窗口 = 视口 + 上下 overscan，且不越界。
function checkVisibleRange() {
  const off = buildOffsets(new Array(100).fill(100), 100)
  const r = visibleRange(off, 1000, 300, 4)
  check('窗口含视口内的条目', r.start <= 10 && r.end >= 12, JSON.stringify(r))
  check('窗口两端各留 overscan', r.start === 6 && r.end === 17, JSON.stringify(r))
  const top = visibleRange(off, 0, 300, 4)
  check('顶部窗口不越下界', top.start === 0, JSON.stringify(top))
  const bottom = visibleRange(off, 9000, 300, 4)
  check('底部窗口不越上界', bottom.end === 97, JSON.stringify(bottom))
  const none = visibleRange([0], 0, 300, 4)
  check('空列表 ⇒ 窗口为空', rangeCount(none) === 0)
  check('overscan 默认值 = 4', OVERSCAN === 4)
  check('默认估高 = 120', DEFAULT_ITEM_H === 120)
}

// T5：源码层防复活 —— 内核不许引入 DOM 依赖（纯函数才能单测）。
function checkPureModule() {
  check('vlist.js 不 import 任何模块（纯函数 ⇒ 可单测）', !/^\s*import\s/m.test(vlistSrc))
  check('vlist.js 不碰 document/window', !/document\.|window\./.test(vlistSrc))
  check('vlist.js 导出四个核心函数',
    /export function buildOffsets/.test(vlistSrc)
    && /export function indexAt/.test(vlistSrc)
    && /export function visibleRange/.test(vlistSrc)
    && /export function averageHeight/.test(vlistSrc))
  check('vlist.js 导出观察集合增量与高度表失效判定',
    /export function diffObserved/.test(vlistSrc)
    && /export function heightsStale/.test(vlistSrc))
}

// T6：观察集合增量 —— 滚出窗口的必须能算出来（否则 unobserve 不到 ⇒ 内存只涨不落）。
function checkDiffObserved() {
  const e1 = { tag: 'a-1' }
  const e2 = { tag: 'b-1' }
  const e2b = { tag: 'b-2' }
  const prev = new Map([['a', e1], ['b', e2]])
  const same = diffObserved(prev, new Map([['a', e1], ['b', e2]]))
  check('没变化 ⇒ add 为空', same.add.length === 0, JSON.stringify(same.add))
  check('没变化 ⇒ remove 为空', same.remove.length === 0, JSON.stringify(same.remove))
  const added = diffObserved(prev, new Map([['a', e1], ['b', e2], ['c', e2b]]))
  check('新出现的条目 ⇒ 进 add', added.add.includes('c'), JSON.stringify(added.add))
  const removed = diffObserved(prev, new Map([['a', e1]]))
  check('消失的条目 ⇒ 进 remove', removed.remove.includes('b'), JSON.stringify(removed.remove))
  const swapped = diffObserved(prev, new Map([['a', e1], ['b', e2b]]))
  check('同 id 换了元素 ⇒ 进 add（要 observe 新节点）', swapped.add.includes('b'), JSON.stringify(swapped.add))
  check('同 id 换了元素 ⇒ 也进 remove（要 unobserve 旧节点）',
    swapped.remove.includes('b'), JSON.stringify(swapped.remove))
  check('空表 ⇒ 两边都空', diffObserved(new Map(), new Map()).add.length === 0)
}

// T7：高度表失效判定 —— 换了会话/Agent ⇒ 旧表作废（跨会话不留死条目）。
function checkHeightsStale() {
  const h = new Map([['m1', 100], ['m2', 120]])
  check('高度表为空 ⇒ 不算失效', heightsStale(new Map(), [{ id: 'x' }]) === false)
  check('列表与表有交集 ⇒ 不算失效（同一批消息）',
    heightsStale(h, [{ id: 'm1' }, { id: 'm9' }]) === false)
  check('列表与表毫无交集 ⇒ 失效（换了会话/Agent）',
    heightsStale(h, [{ id: 'z1' }, { id: 'z2' }]) === true)
  check('列表为空 ⇒ 不算失效（还没内容）', heightsStale(h, []) === false)
  check('表为 undefined ⇒ 不算失效', heightsStale(undefined, [{ id: 'z' }]) === false)
}

console.log('\nT1 偏移表')
checkOffsets()
console.log('\nT2 平均高度')
checkAverage()
console.log('\nT3 indexAt')
checkIndexAt()
console.log('\nT4 visibleRange')
checkVisibleRange()
console.log('\nT5 源码层防复活')
checkPureModule()
console.log('\nT6 观察集合增量（unobserve 的依据）')
checkDiffObserved()
console.log('\nT7 高度表失效判定')
checkHeightsStale()

console.log(`\n${'='.repeat(50)}`)
console.log(`PASS ${pass} / ${pass + fail}`)
if (fail) {
  console.log('FAIL 明细：')
  failures.forEach((f) => console.log('  - ' + f))
  process.exit(1)
}
console.log('ALL PASS')
