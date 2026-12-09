// statusbar.test.mjs —— Z1 StatusBar（.ae-topbar）的**真 DOM** 契约测试（Playwright）
//
// 本文件锁三件事：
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
  else { fail++; failures.push(name + (detail ? ' — ' + detail : '')); console.log('  FAIL  ' + name + (detail ? ' — ' + detail : '')) }
}

// 取某个用例的 .ae-topbar 文本 / 按钮数 / 药丸数
const readCase = (page, name) => page.evaluate((n) => {
  const el = document.querySelector(`.case[data-case="${n}"] .ae-topbar`)
  if (!el) return null
  const pills = Array.from(el.querySelectorAll('.pill'))
  return {
    text: el.textContent || '',
    buttons: el.querySelectorAll('button').length,
    buttonText: Array.from(el.querySelectorAll('button')).map((b) => b.textContent || '').join('|'),
    pills: pills.map((p) => p.textContent || ''),
    pillTitles: pills.map((p) => p.getAttribute('title') || ''),
    meta: (el.querySelector('.ae-meta') || {}).textContent || '',
  }
}, name)


// 起 vite dev server + 开 chromium + 打开 harness 页
async function openHarness() {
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
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })
  await page.goto(`${base}/e2e/statusbar-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.ae-topbar', { timeout: 10000 })
  return { server, browser, page, pageErrors }
}

  //   ① 顶栏里**没有**「中断本轮」按钮（中断能力仍在输入框区的发送按钮 + Esc 快捷键）
  // ================= ① 去掉「中断本轮」按钮 =================
async function testNoStopButton(ctx) {
  const { page } = ctx
  console.log('\n① 顶栏不再有「中断本轮」按钮')
  for (const c of ['tps', 'notps', 'progress']) {
    const s = await readCase(page, c)
    check(`[${c}] 顶栏里 0 个按钮`, s && s.buttons === 0, s ? `buttons=${s.buttons} text=${s.buttonText}` : 'no case')
    check(`[${c}] 顶栏文本里没有「中断本轮」`, s && !s.text.includes('中断本轮'), s ? s.text : '')
    check(`[${c}] 顶栏文本里没有 Esc 键帽文案`, s && !s.text.toLowerCase().includes('esc'), s ? s.text : '')
  }
}

  //   ② 顶栏里**没有** conversation_id / project_id 两枚药丸
  // ================= ② 去掉 conv / project 药丸 =================
async function testNoPills(ctx) {
  const { page } = ctx
  console.log('\n② 顶栏不再有 conversation_id / project_id 药丸')
  for (const c of ['tps', 'notps', 'progress']) {
    const s = await readCase(page, c)
    check(`[${c}] 顶栏里 0 枚 .pill 药丸`, s && s.pills.length === 0, s ? JSON.stringify(s.pills) : '')
    check(`[${c}] 顶栏文本里没有 conv / project 字样`,
      s && !/\bconv\b/i.test(s.text) && !/project/i.test(s.text), s ? s.text : '')
    check(`[${c}] 顶栏里没有 conversation_id / project_id 的 title`,
      s && !s.pillTitles.some((t) => /conversation_id|project_id/.test(t)), s ? JSON.stringify(s.pillTitles) : '')
  }
}

  //   ③ ae-meta 里有「每秒 x token」（tok/s）：有真值才显示，没值**不显示**
  //      （不许拿字符数冒充 token）
  // ================= ③ ae-meta 里的「每秒 x token」 =================
async function testTokPerSec(ctx) {
  const { page } = ctx
  console.log('\n③ ae-meta 显示「每秒 x token」（tok/s）')
  const tps = await readCase(page, 'tps')
  check('有速率时 meta 里出现 tok/s', tps && /tok\/s/.test(tps.meta), tps ? tps.meta : '')
  check('有速率时 tok/s 数值正确（42.13 ⇒ 42.1 tok/s）', tps && tps.meta.includes('42.1 tok/s'), tps ? tps.meta : '')

  const notps = await readCase(page, 'notps')
  check('无速率时 meta 里**不出现** tok/s（不拿字符数冒充 token）', notps && !/tok\/s/.test(notps.meta), notps ? notps.meta : '')

  const prog = await readCase(page, 'progress')
  check('进度与 tok/s 各占一格（同一行里同时出现）',
    prog && /tok\/s/.test(prog.meta) && /3\/10/.test(prog.meta), prog ? prog.meta : '')
  check('进度文案保留（label + cur/total）', prog && prog.meta.includes('抓取中'), prog ? prog.meta : '')
}

  // ================= ④ 静态防复活（源码层） =================
async function testSourceGuard(ctx) {
  console.log('\n④ 源码层防复活')
  const fs = await import('fs')
  const src = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/col/StatusBar.jsx'), 'utf8')
  // 🔴 只查**代码**，不查注释：文件头的说明里会提到「中断本轮」（说明改了什么），
  //    那是给人看的，不是渲染出来的按钮 ⇒ 查「有没有 button 元素 / 有没有 onStop 回调」。
  check('StatusBar.jsx 里不再有 <button> 元素', !/<button/.test(src), '')
  check('StatusBar.jsx 里不再有 onStop 回调（按钮已移除）', !src.includes('onStop'), '')
  check('StatusBar.jsx 里不再有 shortConv（conv 药丸的取短函数）', !src.includes('shortConv'), '')
  check('StatusBar.jsx 里不再有 ae-spacer（顶栏右侧那根撑开弹簧）', !src.includes('ae-spacer'), '')
  const scss = fs.readFileSync(path.join(webuiRoot, 'src/styles/bands/shell_a.scss'), 'utf8')
  check('shell_a.scss 里 .ae-spacer 规则已删（没有元素的样式就是死代码）', !scss.includes('.ae-spacer'), '')
}

  // favicon / 资源 404 不算 JS 报错（与 appbar.test.mjs 同口径）
async function testNoJsErrors(ctx) {
  const { pageErrors } = ctx
  const realErrors = pageErrors.filter((e) => !/favicon|Failed to load resource/i.test(e))
  check('页面无 JS 报错', realErrors.length === 0, realErrors.slice(0, 3).join(' | '))
}

async function main() {
  const { server, browser, page, pageErrors } = await openHarness()
  const ctx = { page, pageErrors }

  await testNoStopButton(ctx)
  await testNoPills(ctx)
  await testTokPerSec(ctx)
  await testSourceGuard(ctx)
  await testNoJsErrors(ctx)

  await browser.close()
  await server.close()

  console.log(`\n========== ${pass} passed, ${fail} failed ==========`)
  if (failures.length) { console.log('失败项：\n  - ' + failures.join('\n  - ')) }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error(e); process.exit(2) })

// 起因（用户 2026-10-22）：
//   「ae-topbar 里面 把中断本轮的按钮去掉，conversationid,projectid 也去掉。
//     ae-meta 里面 增加 每秒 x token 信息。」
//
// 用法（在 webui/ 下）：node e2e/statusbar.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
