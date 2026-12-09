// longtext.test.mjs —— 长文本「按页展开」的真 DOM 契约（思考块 / 工具调用块 / 工具输出三路）
// 锁 2026-11-01 事故的根因修复：展开 137KB 思考全文会一次性灌进 DOM ⇒ 渲染进程被 V8 打死
// 跑法：cd webui && node e2e/longtext.test.mjs；场景清单与踩坑见 test/index.md
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

// 直接指向本机已缓存的 chromium（不走 playwright 的版本校验/下载）
const EXE = process.env.CHROME_PATH ||
  ''

// 每页字符数（与 LongText 的 PAGE_SIZE 对齐）。
const PAGE = 8192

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

// 量某个文本块的字符数（DOM 里的真实长度，不是源码里的长度）。
async function textLen(page, sel) {
  return page.evaluate((s) => {
    const el = document.querySelector(s)
    return el ? el.textContent.length : -1
  }, sel)
}

// 折叠块（思考块 / 工具调用块）上**已挂载**的长文本字符数（证明没有一次性灌全文）。
async function mountedLen(page) {
  return page.evaluate(() => {
    const sels = ['.think-txt', '.toolblk-txt']
    return sels.reduce((n, s) => {
      const el = document.querySelector(s)
      return n + (el ? el.textContent.length : 0)
    }, 0)
  })
}

// T1：折叠态只有一小段预览，思考全文不进 DOM。
async function checkCollapsed(page) {
  check('折叠态没有 .think-b（展开体未挂载）', await page.locator('.think-b').count() === 0)
  const previewLen = await textLen(page, '.think-run')
  check('折叠态预览 ≤ 241 字符（240 + 省略号）', previewLen > 0 && previewLen <= 241, 'len=' + previewLen)
  const mounted = await mountedLen(page)
  check('折叠态时全文没进 DOM', mounted === 0, 'mounted=' + mounted)
}

// T2~T5：思考块展开 ⇒ 只挂一页 ⇒ 再显示 ⇒ 全部展开 ⇒ 收起。
async function checkThinkPaging(page, thinkLen) {
  await page.locator('.think-h').first().click()
  await page.waitForSelector('.think-txt', { timeout: 5000 })
  let len = await textLen(page, '.think-txt')
  check('展开后思考正文 = 一页（' + PAGE + ' 字符）', len === PAGE, 'len=' + len)
  check('展开后仍远小于全文（' + thinkLen + '）', len < thinkLen / 10, 'len=' + len)
  const mounted = await mountedLen(page)
  check('页面已挂载的长文本总量 = 一页', mounted === PAGE, 'mounted=' + mounted)

  await page.locator('.think-b .lt-more', { hasText: '再显示' }).first().click()
  len = await textLen(page, '.think-txt')
  check('再显示一次后 = 两页', len === PAGE * 2, 'len=' + len)

  await page.locator('.think-b .lt-more', { hasText: '全部展开' }).first().click()
  len = await textLen(page, '.think-txt')
  check('全部展开后 = 全文长度', len === thinkLen, 'len=' + len + ' want=' + thinkLen)

  await page.locator('.think-b .lt-more', { hasText: '收起' }).first().click()
  len = await textLen(page, '.think-txt')
  check('收起后 = 一页', len === PAGE, 'len=' + len)
}

// T6：工具调用原文块同样按页展开。
async function checkToolPaging(page, toolLen) {
  await page.locator('.toolblk-h').first().click()
  await page.waitForSelector('.toolblk-txt', { timeout: 5000 })
  let len = await textLen(page, '.toolblk-txt')
  check('展开工具调用原文 = 一页', len === PAGE, 'len=' + len)
  await page.locator('.toolblk-b .lt-more', { hasText: '全部展开' }).first().click()
  len = await textLen(page, '.toolblk-txt')
  check('全部展开工具调用原文 = 全文长度', len === toolLen, 'len=' + len + ' want=' + toolLen)
}

// T7：工具输出（LongText 直挂）同样按页展开。
async function checkOutPaging(page, outLen) {
  let len = await textLen(page, '.lt-direct-txt')
  check('工具输出默认只挂一页', len === PAGE, 'len=' + len)
  await page.locator('.lt-direct .lt-more', { hasText: '再显示' }).first().click()
  len = await textLen(page, '.lt-direct-txt')
  check('工具输出再显示一次 = 两页', len === PAGE * 2, 'len=' + len)
  await page.locator('.lt-direct .lt-more', { hasText: '全部展开' }).first().click()
  len = await textLen(page, '.lt-direct-txt')
  check('工具输出全部展开 = 全文长度', len === outLen, 'len=' + len + ' want=' + outLen)
}

// T8：全程无未捕获异常（favicon / 资源 404 不算 JS 报错，与其它 harness 测试同口径）。
function checkNoErrors(pageErrors) {
  const realErrors = pageErrors.filter((e) => !/Failed to load resource|404 \(Not Found\)/.test(e))
  check('加载与展开过程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/longtext-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.think', { timeout: 10000 })
  const LENS = await page.evaluate(() => window.__lt)

  console.log('\nT1 折叠态：思考块只有一小段预览，全文不进 DOM')
  await checkCollapsed(page)
  console.log('\nT2~T5 思考块：展开 ⇒ 一页 ⇒ 再显示 ⇒ 全部展开 ⇒ 收起')
  await checkThinkPaging(page, LENS.think)
  console.log('\nT6 工具调用原文块同样按页展开')
  await checkToolPaging(page, LENS.tool)
  console.log('\nT7 工具输出（LongText 直挂）同样按页展开')
  await checkOutPaging(page, LENS.out)
  console.log('\nT8 无未捕获异常')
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
