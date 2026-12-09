// agentconv.test.mjs —— 「点子 Agent ⇒ 对话区实时切到它的对话记录」的**真 DOM** 契约。
// 锁住：①默认显示主 Agent 的对话 ②点子 Agent ⇒ 对话区换成它的轮次与正文
//      ③运行中但没内容的子 Agent ⇒ 显示「正在运行…」 ④点主 Agent ⇒ 切回来。
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'node:path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

const EXE = process.env.CHROME_PATH ||
  ''

let pass = 0
let fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++
    failures.push(name + (detail ? '  ⇒ ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? '  ⇒ ' + detail : ''))
  }
}
function checkEq(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++
    failures.push(name + '  ⇒ 实际 ' + a + ' / 期望 ' + e)
    console.log('  FAIL  ' + name + '  ⇒ 实际 ' + a + ' / 期望 ' + e)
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
  const port = typeof addr === 'object' && addr ? addr.port : server.config.port
  return { server, base: `http://127.0.0.1:${port}` }
}

// 对话区当前显示什么（真 DOM）。
async function convText(page) {
  return page.evaluate(() => {
    const el = document.querySelector('.conv .scroll .wrap')
    return el ? (el.innerText || '').replace(/\s+/g, ' ').trim() : ''
  })
}

// T1：默认显示主 Agent 的对话。
async function checkMainByDefault(page) {
  console.log('\nT1 默认：主 Agent 的对话')
  const t = await convText(page)
  check('主 Agent 的正文在', t.includes('帮我把这个功能做完'), true)
  check('主 Agent 的轮次徽标在', t.includes('r1'), true)
  check('子 Agent 的正文不在', !t.includes('方案初稿写完了'), true)
}

// T2：点子 Agent ②（已结束、有记录）⇒ 换成它的对话。
async function checkSwitchToSub(page) {
  console.log('\nT2 点子 Agent ⇒ 对话区换成它的记录')
  await page.click('.agbar .agbx.sub >> nth=1')
  await page.waitForTimeout(150)
  const t = await convText(page)
  check('子 Agent 的正文在', t.includes('方案初稿写完了'), true)
  check('子 Agent 的标题在', t.includes('写方案'), true)
  check('主 Agent 的正文不在了', !t.includes('帮我把这个功能做完'), true)
  const sel = await page.evaluate(() => Array.from(document.querySelectorAll('.agbx'))
    .map((b) => b.classList.contains('sel')))
  checkEq('选中态在第二个方框', sel, [false, false, true])
}

// T3：点子 Agent ①（运行中、无内容）⇒ 显示「正在运行…」。
async function checkRunningSub(page) {
  console.log('\nT3 点运行中的子 Agent ⇒ 「正在运行…」')
  await page.click('.agbar .agbx.sub >> nth=0')
  await page.waitForTimeout(150)
  const t = await convText(page)
  check('显示正在运行提示', t.includes('正在运行'), true)
  check('提示里带子 Agent 标题', t.includes('调研竞品'), true)
}

// T4：点主 Agent ⇒ 切回。
async function checkSwitchBack(page) {
  console.log('\nT4 点主 Agent ⇒ 切回主对话')
  await page.click('.agbx.main')
  await page.waitForTimeout(150)
  const t = await convText(page)
  check('主 Agent 的正文回来了', t.includes('帮我把这个功能做完'), true)
  check('子 Agent 的正文不在', !t.includes('方案初稿写完了'), true)
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE })
  const page = await browser.newPage({ viewport: { width: 1440, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/agentconv-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.agbx', { timeout: 10000 })
  await page.waitForSelector('.conv .msg', { timeout: 10000 })

  await checkMainByDefault(page)
  await checkSwitchToSub(page)
  await checkRunningSub(page)
  await checkSwitchBack(page)

  console.log('\nT5 无未捕获异常')
  const realErrors = pageErrors.filter((e) => !/Failed to load resource|404 \(Not Found\)/.test(e))
  check('加载过程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))

  await browser.close()
  await server.close()

  console.log('\n' + '='.repeat(50))
  console.log(`PASS ${pass} / ${pass + fail}`)
  if (fail) {
    console.log('\n失败项：')
    for (const f2 of failures) console.log('  - ' + f2)
    process.exit(1)
  }
  console.log('ALL PASS')
}

main().catch((e) => {
  console.error(e)
  process.exit(1)
})
