// vlist.test.mjs —— 虚拟消息列表（变高）的真 DOM 契约
// 锁 2026-11-01 事故的**结构**面：会话条数无上限 ⇒ 全量挂进 DOM ⇒ 渲染进程被撑爆。
// 跑法：cd webui && node e2e/vlist.test.mjs；场景清单与踩坑见 test/index.md
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import fs from 'fs'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

// 直接指向本机已缓存的 chromium（不走 playwright 的版本校验/下载）
const EXE = process.env.CHROME_PATH ||
  ''

// 虚拟窗口的规模上限（视口 400px + 上下各 overscan 4 条 ⇒ 远小于这个数）。
const MAX_MOUNTED = 30

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++; failures.push(name + (detail ? ' — ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? ' — ' + detail : ''))
  }
}

async function startServer() {
  const server = await createServer({
    root: webuiRoot,
    configFile: path.join(webuiRoot, 'vite.config.js'),
    server: { host: '127.0.0.1', port: 0, strictPort: false, probePort: false },
  })
  await server.listen()
  const addr = server.httpServer.address()
  const port = typeof addr === 'object' && addr ? addr.port : server.config.server.port
  const base = `http://127.0.0.1:${port}`
  console.log(`vite dev @ ${base}`)
  return { server, base }
}

// DOM 里挂着的条目数（.vlist-item）。
async function mounted(page) {
  return page.locator('.vlist-item').count()
}

// 已挂载条目的 id 列表（按 DOM 顺序）。
async function mountedIds(page) {
  return page.evaluate(() => Array.from(
    document.querySelectorAll('.vlist-item')).map((el) => el.getAttribute('data-vid')))
}

// 视口顶部那条（第一个底边越过容器顶的条目 id）。
async function topVisibleId(page) {
  return page.evaluate(() => {
    const c = document.querySelector('.vscroll')
    const top = c.getBoundingClientRect().top
    for (const el of document.querySelectorAll('.vlist-item')) {
      if (el.getBoundingClientRect().bottom > top + 1) return el.getAttribute('data-vid')
    }
    return ''
  })
}

// 某条目相对容器顶的偏移（px）。
async function offsetOf(page, id) {
  return page.evaluate((mid) => {
    const c = document.querySelector('.vscroll')
    const el = document.querySelector(`[data-vid="${mid}"]`)
    if (!el) return null
    return el.getBoundingClientRect().top - c.getBoundingClientRect().top
  }, id)
}

// 滚动容器的几何量。
async function geo(page) {
  return page.evaluate(() => {
    const c = document.querySelector('.vscroll')
    return { scrollTop: c.scrollTop, scrollHeight: c.scrollHeight, clientHeight: c.clientHeight }
  })
}

// T1：首屏只挂一小段（不是全部 200 条）。
async function checkBounded(page, total) {
  const n = await mounted(page)
  check('首屏挂载条目数 < 上限（没全量进 DOM）', n < MAX_MOUNTED, 'mounted=' + n)
  check('首屏挂载条目数 > 0', n > 0, 'mounted=' + n)
  const g = await geo(page)
  check('滚动条反映全部内容高度（' + total + ' 条）', g.scrollHeight > g.clientHeight * 5,
    'scrollHeight=' + g.scrollHeight + ' clientHeight=' + g.clientHeight)
}

// T2：首屏落在**最后一段**（打开会话就是看最新消息）。
async function checkInitialAtEnd(page) {
  const ids = await mountedIds(page)
  const last = ids[ids.length - 1]
  check('首屏挂的是最后一条消息', last === 'm199', 'last=' + last)
}

// T3：滚到顶部 ⇒ 窗口跟着走（挂的是最前面那几条）。
async function checkScrollTop(page) {
  await page.evaluate(() => { document.querySelector('.vscroll').scrollTop = 0 })
  await page.waitForTimeout(400)
  const ids = await mountedIds(page)
  check('滚到顶部后挂载的最前一条 = m0', ids[0] === 'm0', 'first=' + ids[0])
  const n = await mounted(page)
  check('滚到顶部后仍然只挂一小段', n < MAX_MOUNTED, 'mounted=' + n)
}

// T4：滚到中间 ⇒ 窗口落在中间那几条。
async function checkScrollMiddle(page) {
  await page.evaluate(() => {
    const c = document.querySelector('.vscroll')
    c.scrollTop = Math.floor((c.scrollHeight - c.clientHeight) / 2)
  })
  await page.waitForTimeout(400)
  const ids = await mountedIds(page)
  const nums = ids.map((x) => Number(x.slice(1))).filter((x) => !Number.isNaN(x))
  const mid = Math.min(...nums)
  check('滚到中间后挂载区间在中段', mid > 50 && mid < 150, 'first=' + ids[0] + ' last=' + ids[ids.length - 1])
}

// T5：按 id 跳转（索引条点「跳到某条消息」用；虚拟化后目标可能没挂载）。
async function checkScrollToId(page) {
  await page.evaluate(() => window.__vl.scrollToId('m40'))
  await page.waitForTimeout(400)
  const ids = await mountedIds(page)
  check('跳到 m40 后它被挂载了', ids.includes('m40'), 'ids=' + ids.join(','))
  const off = await offsetOf(page, 'm40')
  const vh = (await geo(page)).clientHeight
  // 目标上方那些条目没挂载过 ⇒ 高度是估的 ⇒ 位置有误差 ⇒ 只要求「落在视口里」。
  check('m40 落在视口内（估高误差不至于跳出视口）',
    off !== null && off > -20 && off < vh, 'offset=' + off + ' vh=' + vh)
}

// T6：锚点 —— 视口上方那条变高 ⇒ 视口内容**不跳**。
async function checkAnchor(page) {
  await page.evaluate(() => window.__vl.scrollToId('m100'))
  await page.waitForTimeout(400)
  const before = await topVisibleId(page)
  const beforeOff = await offsetOf(page, before)
  const idx = Number(before.slice(1))
  // 把视口上方的一条（锚点之前）加高 120px。
  await page.evaluate((i) => window.__vl.grow(i, 120), idx - 2)
  await page.waitForTimeout(500)
  const after = await topVisibleId(page)
  const afterOff = await offsetOf(page, after)
  check('上方条目变高后视口首条没变', after === before, 'before=' + before + ' after=' + after)
  check('上方条目变高后视口首条的偏移没变', Math.abs((afterOff ?? 0) - (beforeOff ?? 0)) < 3,
    'before=' + beforeOff + ' after=' + afterOff)
}

// T7：源码层防复活 —— Conv.jsx 真的接上了虚拟列表。
function checkSourceWiring() {
  const read = (p) => fs.readFileSync(p, 'utf8')
  const conv = read(path.join(webuiRoot, 'src/components/zone/col/Conv.jsx'))
  const vl = read(path.join(webuiRoot, 'src/components/shared/VirtualMsgList.jsx'))
  const css = read(path.join(webuiRoot, 'src/styles/bands/shell_a.scss'))
  check('Conv.jsx 按条数决定是否虚拟化', /virtualized = messages\.length > VIRTUAL_MIN/.test(conv))
  check('Conv.jsx 长会话走 VirtualMsgList', /<VirtualMsgList/.test(conv))
  check('Conv.jsx 虚拟化时不叠加「翻页校正」（否则两处都校 ⇒ 位置跳）',
    /if \(virtualized\) return/.test(conv))
  check('VirtualMsgList 用 ResizeObserver 实测高度',
    /ResizeObserver/.test(vl) && /offsetHeight/.test(vl))
  check('VirtualMsgList 按 id 记锚点（高度变化不跳变）',
    /anchorRef/.test(vl) && /data-vid/.test(vl))
  check('样式有 .vlist / .vlist-item（定位容器 + 绝对定位条目）',
    /\.vlist-item/.test(css) && /\.vlist\s*\{/.test(css))
  check('VirtualMsgList 必须 unobserve 滚出窗口的节点（观察器只该看着当前挂着的节点）',
    /unobserve/.test(vl))
  check('VirtualMsgList 按元素身份算观察增量（只按 id 算 ⇒ 旧节点漏摘）',
    /diffObserved/.test(vl))
}

// T8：观察集合不许随滚动膨胀（滚出窗口的必须摘掉 ⇒ 观察器只看着当前挂着的节点）。
async function checkObservedBounded(page) {
  // 在整条列表上来回滚 10 个位置 ⇒ 「曾经观察过」的集合会很大；正确的实现里观察集合 ≈ 当前窗口。
  for (let i = 0; i <= 10; i++) {
    await page.evaluate((k) => {
      const c = document.querySelector('.vscroll')
      c.scrollTop = Math.floor((c.scrollHeight - c.clientHeight) * (k / 10))
    }, i)
    await page.waitForTimeout(160)
  }
  const observed = await page.evaluate(() => window.__vl.observedIds())
  const n = await mounted(page)
  pageIds = new Set(await mountedIds(page))
  check('观察集合 ≈ 当前挂载数（没随滚动膨胀）', observed.length <= n + 2,
    'observed=' + observed.length + ' mounted=' + n)
  check('观察集合远小于总条数（没把整段历史都攥住）', observed.length < 60,
    'observed=' + observed.length)
  check('观察集合里的 id 都是当前 DOM 里挂着的',
    observed.every((id) => pageIds.has(id)), 'observed=' + observed.join(','))
}

// 当前 DOM 里挂着的条目 id 集合（给上面那条断言用）。
let pageIds = new Set()

// T9：全程无未捕获异常（favicon / 资源 404 不算 JS 报错，与其它 harness 测试同口径）。
function checkNoErrors(pageErrors) {
  const realErrors = pageErrors.filter((e) => !/Failed to load resource|404 \(Not Found\)/.test(e))
  check('虚拟列表过程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/vlist-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.vlist-item', { timeout: 10000 })
  const C = await page.evaluate(() => window.__vlConst)

  console.log('\nT1 首屏只挂一小段（DOM 规模与会话长度解耦）')
  await checkBounded(page, C.count)
  console.log('\nT2 首屏落在最后一段')
  await checkInitialAtEnd(page)
  console.log('\nT3 滚到顶部 ⇒ 窗口跟着走')
  await checkScrollTop(page)
  console.log('\nT4 滚到中间 ⇒ 窗口落在中段')
  await checkScrollMiddle(page)
  console.log('\nT5 按 id 跳转')
  await checkScrollToId(page)
  console.log('\nT6 锚点：上方条目变高不跳变')
  await checkAnchor(page)
  console.log('\nT7 源码层防复活')
  checkSourceWiring()
  console.log('\nT8 观察集合不许随滚动膨胀')
  await checkObservedBounded(page)
  console.log('\nT9 无未捕获异常')
  checkNoErrors(pageErrors)

  await browser.close()
  await server.close()

  console.log(`\n${'='.repeat(50)}`)
  console.log(`PASS ${pass} / ${pass + fail}`)
  if (fail) {
    console.log('FAIL 明细：')
    failures.forEach((f2) => console.log('  - ' + f2))
    process.exit(1)
  }
  console.log('ALL PASS')
}

main().catch((e) => { console.error(e); process.exit(1) })
