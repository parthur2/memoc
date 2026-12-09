// memguard.test.mjs —— 渲染进程内存高水位 ⇒ 页面主动降级 的真 DOM 契约
// 锁 2026-11-01 事故的**预防**面：渲染进程被 OOM 打死 ⇒ 页面当场崩；只有让页面提前
// 知道水位高、主动收起展开内容，才有可能不走到那一步（跑法见 test/index.md）。
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import fs from 'fs'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')
const repoRoot = path.resolve(webuiRoot, '..')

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

// 文本块的真实字符数（DOM 里的长度，不是源码里的长度）。
async function textLen(page, sel) {
  return page.evaluate((s) => {
    const el = document.querySelector(s)
    return el ? el.textContent.length : -1
  }, sel)
}

// 渲染中的轮次块数量（DOM 里 .rblk 的个数）。
async function roundCount(page) {
  return page.locator('.rblk').count()
}

// 「展开更早 N 轮」按钮里的 N（-1 = 按钮不存在）。
async function hiddenRounds(page) {
  return page.evaluate(() => {
    const el = document.querySelector('.rblk-more')
    if (!el) return -1
    const m = /展开更早\s*(\d+)\s*轮/.exec(el.textContent || '')
    return m ? Number(m[1]) : -2
  })
}

// T1：C++ → JS 的接入口存在（页面必须有个函数等着接水位事件）。
async function checkEntryPoint(page) {
  const t = await page.evaluate(() => typeof window.__memocMemGuard)
  check('window.__memocMemGuard 是函数（C++ 有地方推事件）', t === 'function', 'type=' + t)
}

// T2：常态基线 —— 轮次窗口 12、思考折叠、长文本只挂一页。
async function checkBaseline(page) {
  check('常态渲染 12 个轮次块（窗口 12）', await roundCount(page) === 12, 'n=' + await roundCount(page))
  check('常态「展开更早」= 8 轮', await hiddenRounds(page) === 8, 'n=' + await hiddenRounds(page))
  check('常态思考块是折叠的（.think-b 未挂载）', await page.locator('.think-b').count() === 0)
  check('常态长文本只挂一页', await textLen(page, '.lt-direct-txt') === PAGE)
}

// T3：先手动展开思考块与长文本（制造内存大头）。
async function checkExpandFirst(page) {
  await page.locator('.think-h').first().click()
  await page.waitForSelector('.think-txt', { timeout: 5000 })
  check('展开后思考正文 = 一页', await textLen(page, '.think-txt') === PAGE)
  await page.locator('.lt-direct .lt-more', { hasText: '再显示' }).first().click()
  check('长文本再显示一次 = 两页', await textLen(page, '.lt-direct-txt') === PAGE * 2)
}

// T4：推高水位 ⇒ 思考块收起、长文本回一页。
async function checkDegradeCollapse(page) {
  await page.evaluate(() => window.__memocMemGuard(1, 2048))
  await page.waitForTimeout(300)
  check('高水位后思考块已收起', await page.locator('.think-b').count() === 0)
  check('高水位后长文本回一页', await textLen(page, '.lt-direct-txt') === PAGE)
}

// T5：高水位 ⇒ 轮次窗口收窄（12 → 3）。
async function checkDegradeWindow(page) {
  check('高水位后渲染 3 个轮次块（降级窗口 3）', await roundCount(page) === 3, 'n=' + await roundCount(page))
  check('高水位后「展开更早」= 17 轮', await hiddenRounds(page) === 17, 'n=' + await hiddenRounds(page))
}

// T6：降级要有人看得见 ⇒ toast 发了「内存偏高」。
async function checkToast(page) {
  const toasts = await page.evaluate(() => window.__toasts || [])
  check('发过「内存偏高」提示', toasts.some((t) => /内存偏高/.test(t)), JSON.stringify(toasts))
}

// T7：水位回落 ⇒ 解除降级（轮次窗口回 12）+ 提示「已回落」。
async function checkRecover(page) {
  await page.evaluate(() => window.__memocMemGuard(0, 512))
  await page.waitForTimeout(300)
  check('回落后渲染 12 个轮次块', await roundCount(page) === 12, 'n=' + await roundCount(page))
  const toasts = await page.evaluate(() => window.__toasts || [])
  check('发过「已回落」提示', toasts.some((t) => /已回落/.test(t)), JSON.stringify(toasts))
}

// T8：源码层防复活 —— 判定在后端、降级动作在前端、接入口在 render 之前装。
function checkSourceWiring() {
  const read = (p) => fs.readFileSync(p, 'utf8')
  const guard = read(path.join(webuiRoot, 'src/lib/memGuard.js'))
  const main = read(path.join(webuiRoot, 'src/main.jsx'))
  const lt = read(path.join(webuiRoot, 'src/components/shared/LongText.jsx'))
  const tl = read(path.join(webuiRoot, 'src/components/shared/ConvTimeline.jsx'))
  const diag = read(path.join(repoRoot, 'src/window/webview_diag.cpp'))
  // 窗口层源码取**整个目录**：窗口层已按职责拆成多个 .cpp（门面 / CEF client / Win32 窗口过程），
  //   断言钉死单个文件名 ⇒ 下次再拆一次就假红（测的是「实现放哪」不是「有没有」）。
  const win = fs.readdirSync(path.join(repoRoot, 'src/window'))
    .filter((f) => f.endsWith('.cpp'))
    .map((f) => read(path.join(repoRoot, 'src/window', f)))
    .join('\n')
  check('memGuard.js 提供 installMemGuard / useMemGuard',
    /export function installMemGuard/.test(guard) && /export function useMemGuard/.test(guard))
  check('main.jsx 在 render 之前装接入口',
    /installMemGuard\(\)/.test(main) &&
    main.indexOf('installMemGuard()') < main.indexOf('createRoot(document.getElementById'))
  check('LongText 订阅水位并在高水位时收回第一页',
    /useMemGuard/.test(lt) && /if \(high\) setPages\(1\)/.test(lt))
  check('ConvTimeline 订阅水位（思考块/工具块收起 + 轮次窗口收窄）',
    /useMemGuard/.test(tl) && /if \(high\) setOpen\(false\)/.test(tl) &&
    /ROUND_WINDOW_DEGRADED/.test(tl))
  check('C++ 看门狗有降级判定并推事件',
    /checkDegrade/.test(diag) && /onDegrade_\(true/.test(diag) &&
    /kRendererRssDegradeMb/.test(diag))
  check('窗口层把水位事件推给页面（__memocMemGuard）',
    /__memocMemGuard/.test(win) && /PushMemGuard/.test(win))
}

// T9：全程无未捕获异常（favicon / 资源 404 不算 JS 报错，与其它 harness 测试同口径）。
function checkNoErrors(pageErrors) {
  const realErrors = pageErrors.filter((e) => !/Failed to load resource|404 \(Not Found\)/.test(e))
  check('降级与恢复过程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/memguard-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.think', { timeout: 10000 })

  console.log('\nT1 C++ → JS 接入口存在')
  await checkEntryPoint(page)
  console.log('\nT2 常态基线：轮次窗口 12 / 思考折叠 / 长文本一页')
  await checkBaseline(page)
  console.log('\nT3 先手动展开思考与长文本')
  await checkExpandFirst(page)
  console.log('\nT4 推高水位 ⇒ 思考收起、长文本回一页')
  await checkDegradeCollapse(page)
  console.log('\nT5 高水位 ⇒ 轮次窗口收窄到 3')
  await checkDegradeWindow(page)
  console.log('\nT6 降级提示可见')
  await checkToast(page)
  console.log('\nT7 水位回落 ⇒ 解除降级')
  await checkRecover(page)
  console.log('\nT8 源码层防复活')
  checkSourceWiring()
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
