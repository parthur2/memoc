// picker.test.mjs —— 项目选择器「新增项目」新链路的 IPC 契约测试（Playwright）
// 2026-10-14 交互改版（用户拍板）：删搜索栏、删旧手输表单，「新增项目」= 原生目录对话框
// （C++ pick_folder）→ 目录名预填可改 → 确认添加。本文件只测前端这一段：
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

const EXE = process.env.CHROME_PATH ||
  ''

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else { fail++; failures.push(name + (detail ? ' — ' + detail : '')); console.log('  FAIL  ' + name + (detail ? ' — ' + detail : '')) }
}
const cmds = (calls, cmd) => calls.filter(c => c.cmd === cmd)
const parseParams = (c) => { try { return JSON.parse(c.params) } catch (_) { return null } }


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
  page.on('console', (m) => {
    // 只收脚本错误；favicon 之类的资源 404 是环境噪音（harness 页没配 icon），不算 JS 报错
    const t = m.text()
    if (m.type() === 'error' && !/Failed to load resource/.test(t)) pageErrors.push('[console] ' + t)
  })
  await page.goto(`${base}/e2e/picker-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.z-modal', { timeout: 10000 })
  const getCalls = () => page.evaluate(() => window.__ipcCalls.map(x => ({ cmd: x.cmd, params: x.params })))
  return { server, browser, page, pageErrors, getCalls }
}

  //   · 搜索栏与旧表单确实不存在（防回归：谁把它们加回来谁跑不绿）
  // ================= T1: 搜索栏已删除 =================
async function testNoSearchBar(ctx) {
  const { page } = ctx
  console.log('\nT1 交互改版防回归：搜索栏 / 旧手输表单不存在')
  check('选择器内无搜索输入栏（.z-srch）', await page.locator('.z-modal .z-srch').count() === 0)
  check('旧「目录路径手输」表单不存在（未选目录前无 .z-addform）',
    await page.locator('.z-modal .z-addform').count() === 0)
  check('项目列表仍渲染（2 行）', await page.locator('.z-modal .z-pick-row').count() === 2)
}

  //   · 发哪些 IPC、什么载荷（pick_folder / 最终 add 的 onAdd 载荷）
  // ================= T2: 点「新增项目」→ 发 pick_folder → 目录名预填 =================
async function testPickFolder(ctx) {
  const { page, getCalls } = ctx
  console.log('\nT2 新增项目 → pick_folder → 名称确认面板（目录名预填）')
  await page.locator('.z-modal-f .z-btn.primary', { hasText: '新增项目' }).click()
  await page.waitForSelector('.z-modal .z-addform', { timeout: 5000 })
  let calls = await getCalls()
  const pf = cmds(calls, 'pick_folder')
  check('恰发 1 条 pick_folder', pf.length === 1, `got ${pf.length}`)
  const pfP = pf.length === 1 ? parseParams(pf[0]) : null
  check('pick_folder 载荷带 title', !!pfP && typeof pfP.title === 'string', JSON.stringify(pfP))
  const nameVal = await page.locator('.z-modal .z-addform input[aria-label="项目名称"]').inputValue()
  check('名称输入预填 = 目录名 demo-project（来自所选路径末段）', nameVal === 'demo-project', `got "${nameVal}"`)
  check('路径输入只读展示所选目录',
    (await page.locator('.z-modal .z-addform input[aria-label="项目目录路径（已选择）"]').inputValue())
      === 'D:\\work\\demo-project')
}

  // ================= T3: 名称可修改 → 确认添加 → onAdd 载荷 =================
async function testNameEditable(ctx) {
  const { page } = ctx
  console.log('\nT3 名称可改 → 确认添加 → onAdd({ path, displayName, alsoCreate })')
  await page.locator('.z-modal .z-addform input[aria-label="项目名称"]').fill('我的项目')
  await page.locator('.z-modal .z-addform .z-btn.primary', { hasText: '确认添加' }).click()
  const added = await page.evaluate(() => window.__added)
  check('onAdd 被调且载荷正确',
    !!added && added.path === 'D:\\work\\demo-project' && added.displayName === '我的项目' && added.alsoCreate === true,
    JSON.stringify(added))
  check('确认后面板收起', await page.locator('.z-modal .z-addform').count() === 0)
}

  //   · 取消目录对话框 = 静默收场（不发 add、面板不出现）
  // ================= T4: 用户取消目录对话框 → 静默收场 =================
async function testCancelDialog(ctx) {
  const { page, getCalls } = ctx
  console.log('\nT4 取消目录对话框（path=""）→ 面板不出现、不发 add')
  await page.evaluate(() => { window.__added = null; window.__pickResult = '' })
  await page.locator('.z-modal-f .z-btn.primary', { hasText: '新增项目' }).click()
  // 假 bridge 的 setTimeout 回包
  await page.waitForTimeout(300)
  const calls = await getCalls()
  check('第二次 pick_folder 已发', cmds(calls, 'pick_folder').length === 2)
  check('取消后面板不出现', await page.locator('.z-modal .z-addform').count() === 0)
  check('取消后 onAdd 不被调', (await page.evaluate(() => window.__added)) === null)
}

  // ================= T5: 取消勾选「同时建会话」→ onAdd.alsoCreate=false =================
async function testAlsoCreate(ctx) {
  const { page } = ctx
  console.log('\nT5 alsoCreate 勾选态随载荷下发')
  await page.evaluate(() => { window.__added = null; window.__pickResult = 'D:/work/another' })
  await page.locator('.z-modal .z-check input[type="checkbox"]').uncheck()
  await page.locator('.z-modal-f .z-btn.primary', { hasText: '新增项目' }).click()
  await page.waitForSelector('.z-modal .z-addform', { timeout: 5000 })
  // 注意：目录名取末段 —— 'D:/work/another' → 'another'
  const nameVal2 = await page.locator('.z-modal .z-addform input[aria-label="项目名称"]').inputValue()
  check('正斜杠路径同样取末段为默认名', nameVal2 === 'another', `got "${nameVal2}"`)
  await page.locator('.z-modal .z-addform .z-btn.primary', { hasText: '确认添加' }).click()
  const added2 = await page.evaluate(() => window.__added)
  check('alsoCreate=false 进载荷',
    !!added2 && added2.alsoCreate === false && added2.displayName === 'another', JSON.stringify(added2))
}

  // ================= 收尾：页面零报错 =================
async function testNoJsErrors(ctx) {
  const { pageErrors } = ctx
  check('页面零 JS 报错', pageErrors.length === 0, pageErrors.slice(0, 3).join(' | '))
}

async function main() {
  const { server, browser, page, pageErrors, getCalls } = await openHarness()
  const ctx = { page, getCalls, pageErrors }

  await testNoSearchBar(ctx)
  await testPickFolder(ctx)
  await testNameEditable(ctx)
  await testCancelDialog(ctx)
  await testAlsoCreate(ctx)
  await testNoJsErrors(ctx)

  await browser.close()
  await server.close()
  console.log(`\n=== ${pass} pass, ${fail} fail ===`)
  if (fail) { console.log('失败项：\n  ' + failures.join('\n  ')); process.exit(1) }
}

main().catch((e) => { console.error(e); process.exit(1) })

// C++ cmdPickFolder（IFileDialog）那段在真壳里验证。
//
// 用法（在 webui/ 下）：node e2e/picker.test.mjs
