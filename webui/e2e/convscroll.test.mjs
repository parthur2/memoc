// convscroll.test.mjs —— 对话区滚动跟随 +「跳到最新消息」按钮 真 DOM 测试（Playwright）
//
// 回应用户 2026-10-25 报障（底部不自动下滚 / 底部图标按钮不见了）；场景清单与踩坑见文件末尾。
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

// 直接指向本机已缓存的 chromium（不走 playwright 的版本校验/下载）
const EXE = process.env.CHROME_PATH ||
  ''

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++; failures.push(name + (detail ? ' — ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? ' — ' + detail : ''))
  }
}

// ---- 起 vite dev server（显式 host:'127.0.0.1'：Windows 上 localhost 会解析成 ::1）----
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

// 滚动容器的几何量（真 DOM 量，不是模拟值）。
const geo = (page) => page.evaluate(() => {
  const el = document.querySelector('.conv .scroll')
  if (!el) return null
  return { scrollTop: el.scrollTop, scrollHeight: el.scrollHeight, clientHeight: el.clientHeight }
})

// 在底部？（离底 < 2px 算到底）
const atBottom = (g) => !!g && (g.scrollHeight - g.scrollTop - g.clientHeight) < 2

async function openPage(base) {
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })
  await page.goto(`${base}/e2e/convscroll-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.conv .scroll', { timeout: 10000 })
  await page.waitForFunction(() => !!window.__conv, null, { timeout: 10000 })
  return { browser, page, pageErrors }
}

// ================= 纯函数判定（lib/convScroll.js） =================
async function testPureLogic(server) {
  console.log('\nT0 判定纯函数（lib/convScroll.js）')
  const m = await server.ssrLoadModule('/src/lib/convScroll.js')
  const at = (scrollTop, scrollHeight, clientHeight) => ({ scrollTop, scrollHeight, clientHeight })
  check('离底距离 = scrollHeight - scrollTop - clientHeight',
    m.distToBottom(at(100, 1000, 400)) === 500, String(m.distToBottom(at(100, 1000, 400))))
  check('贴底（距离 0）⇒ 在底部', m.isAtBottom(at(600, 1000, 400)) === true)
  check('离底 30px（< 阈值 48）⇒ 仍算在底部', m.isAtBottom(at(570, 1000, 400)) === true)
  check('离底 300px ⇒ 不在底部', m.isAtBottom(at(300, 1000, 400)) === false)
  check('内容比视口矮 ⇒ 在底部', m.isAtBottom(at(0, 200, 400)) === true)
  check('内容变高 + 在底部 + 增长前离底 0 ⇒ 要跟随',
    m.shouldFollow({ heightGrew: true, atBottom: true, distBefore: 0 }) === true)
  check('内容变高 + 不在底部 ⇒ 不跟随',
    m.shouldFollow({ heightGrew: true, atBottom: false, distBefore: 0 }) === false)
  check('内容没变 ⇒ 不跟随',
    m.shouldFollow({ heightGrew: false, atBottom: true, distBefore: 0 }) === false)
  check('增长前离底 200px（用户刚往上滚）⇒ 不跟随',
    m.shouldFollow({ heightGrew: true, atBottom: true, distBefore: 200 }) === false)
  check('按钮：不在底部且能滚 ⇒ 显示',
    m.shouldShowJump({ atBottom: false, scrollHeight: 1000, clientHeight: 400 }) === true)
  check('按钮：在底部 ⇒ 不显示',
    m.shouldShowJump({ atBottom: true, scrollHeight: 1000, clientHeight: 400 }) === false)
  check('按钮：内容不溢出 ⇒ 不显示',
    m.shouldShowJump({ atBottom: false, scrollHeight: 300, clientHeight: 400 }) === false)
}

// ================= T1 在底部 + 流式增量 ⇒ 自动跟到底 =================
async function testFollowOnStream(page) {
  console.log('\nT1 在底部 + 流式增量（条数不变）⇒ 自动跟到新底部')
  await page.evaluate(() => { const el = document.querySelector('.conv .scroll'); el.scrollTop = el.scrollHeight })
  await page.waitForTimeout(120)
  const before = await geo(page)
  check('前置：内容确实溢出（能滚）', before && before.scrollHeight > before.clientHeight + 50,
    JSON.stringify(before))
  check('前置：已经在底部', atBottom(before), JSON.stringify(before))
  await page.evaluate(() => window.__conv.push(200))
  await page.waitForTimeout(200)
  const after = await geo(page)
  check('流式增量后仍在底部（自动跟随）', atBottom(after), JSON.stringify(after))
  check('流式增量后视口确实下移了', after && after.scrollTop > before.scrollTop,
    `${before && before.scrollTop} → ${after && after.scrollTop}`)
}

// ================= T2 不在底部 + 流式增量 ⇒ 视口不动 =================
async function testNoFollowWhenAway(page) {
  console.log('\nT2 不在底部 + 流式增量 ⇒ 视口绝不能动')
  await page.evaluate(() => {
    const el = document.querySelector('.conv .scroll')
    el.scrollTop = Math.max(0, el.scrollTop - 400)
  })
  await page.waitForTimeout(150)
  const before = await geo(page)
  check('前置：确实不在底部', before && !atBottom(before), JSON.stringify(before))
  await page.evaluate(() => window.__conv.push(200))
  await page.waitForTimeout(200)
  const after = await geo(page)
  check('不在底部时流式增量不动视口', after && Math.abs(after.scrollTop - before.scrollTop) <= 2,
    `${before && before.scrollTop} → ${after && after.scrollTop}`)
}

// ================= T3 离开底部 ⇒「跳到最新消息」按钮浮现 =================
async function testJumpButtonAppears(page) {
  console.log('\nT3 离开底部 ⇒ 底部那个图标按钮必须浮现')
  await page.evaluate(() => {
    const el = document.querySelector('.conv .scroll')
    el.scrollTop = Math.max(0, el.scrollTop - 300)
  })
  await page.waitForTimeout(200)
  const btn = await page.$('.conv .jumpdown')
  check('离开底部后 .jumpdown 出现在 DOM 里', !!btn)
  if (btn) {
    const visible = await btn.isVisible()
    check('.jumpdown 真的可见（不是藏着的节点）', visible)
    const title = await btn.getAttribute('title')
    const aria = await btn.getAttribute('aria-label')
    check('.jumpdown 保留「跳到最新消息」文案', title === '跳到最新消息' && aria === '滚动到底部',
      `title=${title} aria=${aria}`)
  }
}

// ================= T4 点按钮 ⇒ 回到底部 + 按钮消失 =================
async function testJumpButtonReturns(page) {
  console.log('\nT4 点「跳到最新消息」⇒ 回到底部且按钮消失')
  const btn = await page.$('.conv .jumpdown')
  if (!btn) { check('点按钮：按钮存在', false, '按钮没出现，测不了'); return }
  await btn.click()
  await page.waitForTimeout(700)
  const after = await geo(page)
  check('点按钮后回到底部', atBottom(after), JSON.stringify(after))
  const still = await page.$('.conv .jumpdown')
  check('回到底部后按钮消失', !still)
}

// ================= T5 新消息（条数变多）在底部 ⇒ 同样跟到底 =================
async function testFollowOnNewMessage(page) {
  console.log('\nT5 在底部 + 新消息（条数变多）⇒ 同样跟到底')
  await page.evaluate(() => { const el = document.querySelector('.conv .scroll'); el.scrollTop = el.scrollHeight })
  await page.waitForTimeout(150)
  const before = await geo(page)
  check('前置：在底部', atBottom(before), JSON.stringify(before))
  await page.evaluate(() => window.__conv.addMsg())
  await page.waitForTimeout(250)
  const after = await geo(page)
  check('新消息后仍在底部', atBottom(after), JSON.stringify(after))
  check('新消息后视口确实下移了', after && after.scrollTop > before.scrollTop,
    `${before && before.scrollTop} → ${after && after.scrollTop}`)
}

// 最后一条消息的底边是不是真的在视口里（真正的「看到最新」；只看离底距离会被估高误差骗过）。
const lastMsgInView = (page) => page.evaluate(() => {
  const el = document.querySelector('.conv .scroll')
  if (!el) return null
  const items = el.querySelectorAll('[data-vid]')
  if (!items.length) return null
  const last = items[items.length - 1].getBoundingClientRect()
  const box = el.getBoundingClientRect()
  return { lastBottom: Math.round(last.bottom), viewBottom: Math.round(box.bottom) }
})

// ================= T6 虚拟化路径（长会话走 VirtualMsgList） =================
async function testVirtualFollow(page) {
  console.log('\nT6 虚拟化路径（80 条 ⇒ VirtualMsgList）⇒ 底部时仍要自动跟到底')
  await page.evaluate(() => window.__conv.seedMany(80))
  await page.waitForTimeout(800)
  const hasVlist = await page.$('.conv .vlist')
  check('前置：确实走了虚拟列表（.vlist 在 DOM 里）', !!hasVlist)
  // 等虚拟列表把高度量完（ResizeObserver 是异步的）再定位底部。
  await page.evaluate(() => { const el = document.querySelector('.conv .scroll'); el.scrollTop = el.scrollHeight })
  await page.waitForTimeout(300)
  const before = await geo(page)
  check('前置：内容确实溢出（能滚）', before && before.scrollHeight > before.clientHeight + 50,
    JSON.stringify(before))
  check('前置：已经在底部', atBottom(before), JSON.stringify(before))

  await page.evaluate(() => window.__conv.push(200))
  await page.waitForTimeout(400)
  const afterStream = await geo(page)
  check('虚拟化：流式增量后仍在底部（自动跟随）', atBottom(afterStream), JSON.stringify(afterStream))
  check('虚拟化：流式增量后视口确实下移了',
    afterStream && before && afterStream.scrollTop > before.scrollTop,
    `${before && before.scrollTop} → ${afterStream && afterStream.scrollTop}`)
  const inView = await lastMsgInView(page)
  check('虚拟化：流式增量后最后一条消息的底边在视口内（真的看到最新）',
    inView && inView.lastBottom <= inView.viewBottom + 2, JSON.stringify(inView))

  await page.evaluate(() => window.__conv.addMsg())
  await page.waitForTimeout(400)
  const afterMsg = await geo(page)
  check('虚拟化：新消息后仍在底部', atBottom(afterMsg), JSON.stringify(afterMsg))
  check('虚拟化：新消息后视口确实下移了',
    afterMsg && afterStream && afterMsg.scrollTop > afterStream.scrollTop,
    `${afterStream && afterStream.scrollTop} → ${afterMsg && afterMsg.scrollTop}`)
  const inView2 = await lastMsgInView(page)
  check('虚拟化：新消息后最后一条消息的底边在视口内',
    inView2 && inView2.lastBottom <= inView2.viewBottom + 2, JSON.stringify(inView2))
}

// ================= T7 虚拟化路径：不在底部 ⇒ 视口不动 =================
async function testVirtualNoFollowWhenAway(page) {
  console.log('\nT7 虚拟化路径 + 不在底部 ⇒ 视口绝不能动')
  await page.evaluate(() => {
    const el = document.querySelector('.conv .scroll')
    el.scrollTop = Math.max(0, el.scrollTop - 400)
  })
  await page.waitForTimeout(300)
  const before = await geo(page)
  check('前置：确实不在底部', before && !atBottom(before), JSON.stringify(before))
  await page.evaluate(() => window.__conv.push(200))
  await page.waitForTimeout(400)
  const after = await geo(page)
  check('虚拟化：不在底部时流式增量不动视口', after && Math.abs(after.scrollTop - before.scrollTop) <= 2,
    `${before && before.scrollTop} → ${after && after.scrollTop}`)
}

async function main() {
  const { server, base } = await startServer()
  try {
    await testPureLogic(server)
    const { browser, page, pageErrors } = await openPage(base)
    try {
      await testFollowOnStream(page)
      await testNoFollowWhenAway(page)
      await testJumpButtonAppears(page)
      await testJumpButtonReturns(page)
      await testFollowOnNewMessage(page)
      await testVirtualFollow(page)
      await testVirtualNoFollowWhenAway(page)
      // favicon / 资源 404 不算 JS 报错（与其它 harness 测试同口径）
      const realErrors = pageErrors.filter((e) => !/favicon|Failed to load resource/i.test(e))
      check('全程无未捕获异常 / 控制台报错', realErrors.length === 0, realErrors.join(' | '))
    } finally {
      await browser.close()
    }
  } finally {
    await server.close()
  }
  console.log(`\n${fail === 0 ? 'PASS' : 'FAIL'}  convscroll: ${pass} 通过 / ${fail} 失败`)
  if (fail) { failures.forEach((f) => console.log('  - ' + f)); process.exit(1) }
  process.exit(0)
}

main().catch((e) => { console.error(e); process.exit(1) })

// ---------------------------------------------------------------------------
// 场景清单（为什么要有这组断言）：
//   T0 判定纯函数 —— lib/convScroll.js 走 Vite SSR 加载 = 真源码，不是复制品。
//   T1 在底部 + 流式增量（消息条数不变、正文变长）⇒ 必须自动跟到新底部。
//   T2 不在底部 + 同样的增量 ⇒ 视口绝不能动（不抢用户的滚动位置）。
//   T3 离开底部 ⇒ 右下角「跳到最新消息」按钮必须浮现且真的可见。
//   T4 点它 ⇒ 回到底部，且按钮消失。
//   T5 新消息（条数变多）在底部 ⇒ 同样跟到底（老口径不许回归）。
//   T6 全程无未捕获异常。
//
// 🔴 锁住的真缺陷（2026-10-25 用户报障）：
//   跟随判据写的是 `messages.length` ⇒ 流式时条数不变 ⇒ 永远判不出增长
//   ⇒ 流式期间不跟随；内容涨到视野外时没有发生滚动 ⇒ 不派发 scroll
//   ⇒ showJump 停在 false ⇒ 底部那个图标按钮永远不出现（代码与样式都没被删）。
//
// 🔴 三个必踩点：
//   ① harness 必须复刻真实 DOM 链（.z-shell › .z-body › .main › .col › .conv）——
//      .conv/.scroll 的样式挂在 .z-shell 作用域下 ⇒ 自己造容器 ⇒ 样式不生效
//      ⇒ 量到的滚动几何是假的（表现为「clientHeight == scrollHeight，永不滚动」）。
//   ② 判据要钉「内容高度」不是「条数」——用条数判 ⇒ 流式场景恒绿 ⇒ 闸门假绿。
//   ③ 必须做反向验证：把 Conv.jsx 换回旧实现跑本测试 ⇒ T1 立刻报红
//      （scrollTop 停在 281 不动）⇒ 证明闸门真在测这件事，不是恒绿。
// ---------------------------------------------------------------------------
