// railaux.test.mjs —— Z7 最右图标轨道（IconTrack）+ 辅助区默认页签（AuxPane）的**真 DOM** 契约测试（Playwright）
//
// 本文件锁四件事：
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

const caseEl = (page, name) => page.locator(`.case[data-case="${name}"]`)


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
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })
  await page.goto(`${base}/e2e/railaux-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.case[data-case="rail"] .rail', { timeout: 10000 })
  return { server, browser, page, pageErrors }
}

  //   ① 轨道**外框宽** = 45px（--z7-w 真源 = 45px；border-box ⇒ 1px 左边框算在内）
  // ================= ① 轨道宽度 =================
async function testRailWidth(ctx) {
  const { page } = ctx
  console.log('\n① 最右轨道宽度 = 45px')
  const rail = caseEl(page, 'rail').locator('.rail')
  const railBox = await rail.boundingBox()
  check('轨道外框宽 = 45px（border-box，含 1px 左边框）',
    Math.round(railBox.width) === 45, `width=${railBox.width}`)
  const z7w = await page.evaluate(() =>
    getComputedStyle(document.documentElement).getPropertyValue('--z7-w').trim())
  check('--z7-w 真源 = 45px', z7w === '45px', z7w)
}

  //   ② 轨道里的每个按钮**左右居中**（按钮中心 == 轨道内容盒中心），且不溢出轨道
  // ================= ② 按钮左右居中 =================
async function testButtonsCentered(ctx) {
  const { page } = ctx
  console.log('\n② 轨道里的按钮左右居中')
  const btnInfo = await page.evaluate(() => {
    const rail = document.querySelector('.case[data-case="rail"] .rail')
    const rb = rail.getBoundingClientRect()
    const cs = getComputedStyle(rail)
    const bl = parseFloat(cs.borderLeftWidth) || 0
    // 内容盒中心（排除左边框）—— 按钮该对齐的就是它
    const contentCenter = rb.left + bl + (rb.width - bl) / 2
    const btns = Array.from(rail.querySelectorAll('.rb')).map((b) => {
      const r = b.getBoundingClientRect()
      return {
        w: Math.round(r.width),
        h: Math.round(r.height),
        center: r.left + r.width / 2,
        left: r.left,
        right: r.right,
        railLeft: rb.left,
        railRight: rb.right,
      }
    })
    return { contentCenter, btns }
  })
  check('轨道里有按钮（真组件渲染出来了）', btnInfo.btns.length > 0, `count=${btnInfo.btns.length}`)
  const offCenter = btnInfo.btns.filter((b) => Math.abs(b.center - btnInfo.contentCenter) > 0.5)
  check('每个按钮中心 == 轨道内容盒中心（左右居中）', offCenter.length === 0,
    offCenter.map((b) => `offset=${(b.center - btnInfo.contentCenter).toFixed(2)}`).join(', '))
  const overflow = btnInfo.btns.filter((b) => b.left < b.railLeft - 0.5 || b.right > b.railRight + 0.5)
  check('按钮不溢出轨道', overflow.length === 0, `overflow=${overflow.length}`)
  check('按钮宽 = 34px（轨道收窄后同步收窄）',
    btnInfo.btns.every((b) => b.w === 34), btnInfo.btns.map((b) => b.w).join(','))
  check('按钮是正方块（高 = 34px）',
    btnInfo.btns.every((b) => b.h === 34), btnInfo.btns.map((b) => b.h).join(','))
}

  //   ③ 选中态的左侧高亮条仍贴在轨道**左内边缘**（left = -5px，随按钮宽度同步）
  // ================= ③ 选中态高亮条贴左内边缘 =================
async function testHighlightBar(ctx) {
  const { page } = ctx
  console.log('\n③ 选中态左侧高亮条贴在轨道左内边缘')
  // 先让「警告 / 错误」按钮进入 on 态（它切到日志页 + 告警过滤）
  await caseEl(page, 'rail').locator('.rb[aria-label="警告 / 错误"]').click()
  await page.waitForTimeout(60)
  const barLeft = await page.evaluate(() => {
    const on = document.querySelector('.case[data-case="rail"] .rb.on')
    if (!on) return null
    return getComputedStyle(on, '::before').left
  })
  check('选中态存在（.rb.on）', barLeft !== null, String(barLeft))
  check('高亮条 left = -5px（= 按钮左边缘到轨道内边缘的间距）',
    barLeft === '-5px', String(barLeft))
}

  //   ④ 辅助区默认页签 = 任务步骤（真 DOM：steps 页签高亮 + 步骤面板挂载 + 其余页签**不显示**）
  // ================= ④ 辅助区默认页签 = 任务步骤 =================
async function testAuxDefaultTab(ctx) {
  const { page } = ctx
  console.log('\n④ 辅助区默认只显示「任务步骤」')
  const aux = caseEl(page, 'aux')
  const stepsTab = aux.locator('.aux-tab[data-aux="steps"]')
  check('「任务步骤」页签高亮（默认选中）',
    ((await stepsTab.getAttribute('class')) || '').includes('on'),
    await stepsTab.getAttribute('class'))
  const tabCount = await aux.locator('.aux-tab').count()
  check('页签条只有 1 颗页签（其余四个默认不显示）', tabCount === 1, `count=${tabCount}`)
  for (const t of ['browser', 'feed', 'alert', 'download', 'web']) {
    check(`「${t}」页签默认不显示`,
      (await aux.locator(`.aux-tab[data-aux="${t}"]`).count()) === 0,
      `count=${await aux.locator(`.aux-tab[data-aux="${t}"]`).count()}`)
  }
  check('页签带关闭按钮（.aux-tab-x）',
    (await aux.locator('.aux-tab .aux-tab-x').count()) === 1,
    `count=${await aux.locator('.aux-tab .aux-tab-x').count()}`)
  check('辅助区内容挂着步骤面板（.steps-pane）',
    (await aux.locator('.aux-body .steps-pane').count()) === 1,
    `count=${await aux.locator('.aux-body .steps-pane').count()}`)
  check('步骤卡片渲染出来了（.tstep）',
    (await aux.locator('.aux-body .tstep').count()) === 1,
    `count=${await aux.locator('.aux-body .tstep').count()}`)
  check('项目浏览没有挂载（.pb 不存在）',
    (await aux.locator('.aux-body .pb').count()) === 0,
    `count=${await aux.locator('.aux-body .pb').count()}`)
}

// ================= ⑤ Z7 上部的 aux 页签启动器 =================
async function testAuxLaunchers(ctx) {
  const { page } = ctx
  console.log('\n⑤ Z7 上部有 7 颗 aux 页签启动器')
  const rail = caseEl(page, 'rail')
  for (const label of ['项目浏览', '任务步骤', '工具调用', '警告 / 错误', '下载', '内置浏览器', '文件查看']) {
    check(`轨道里有「${label}」启动器`,
      (await rail.locator(`.rb[aria-label="${label}"]`).count()) === 1,
      `count=${await rail.locator(`.rb[aria-label="${label}"]`).count()}`)
  }
  check('启动器在命令面板**下面**（DOM 顺序：命令面板 → 启动器）',
    await page.evaluate(() => {
      const rail = document.querySelector('.case[data-case="rail"] .rail')
      const btns = Array.from(rail.querySelectorAll('.rb'))
      const idx = (label) => btns.findIndex((b) => b.getAttribute('aria-label') === label)
      const cmd = idx('命令面板')
      const br = idx('项目浏览')
      return cmd >= 0 && br > cmd
    }), '')
}

// ================= ⑤b 轨道启动器 = 开关（已开则关） =================
async function testLauncherToggle(ctx) {
  const { page } = ctx
  console.log('\n⑤b 轨道启动器是开关：没开就开、已开就关')
  const rail = caseEl(page, 'rail')
  const btn = rail.locator('.rb[aria-label="内置浏览器"]')
  const onCount = async () => rail.locator('.rb.on[aria-label="内置浏览器"]').count()
  check('初始：内置浏览器没开（按钮不在 on 态）', (await onCount()) === 0, `count=${await onCount()}`)
  await btn.click()
  await page.waitForTimeout(60)
  check('点一次 ⇒ 打开（按钮进 on 态）', (await onCount()) === 1, `count=${await onCount()}`)
  await btn.click()
  await page.waitForTimeout(60)
  check('再点一次 ⇒ 关掉（按钮退出 on 态）', (await onCount()) === 0, `count=${await onCount()}`)
}

// ================= ⑥ 内置浏览器页签 =================
async function testWebBrowser(ctx) {
  const { page } = ctx
  console.log('\n⑥ 辅助区「内置浏览器」页签')
  const web = caseEl(page, 'web')
  check('有地址栏（.wb-addr）', (await web.locator('.wb-addr').count()) === 1,
    `count=${await web.locator('.wb-addr').count()}`)
  // 🔴 工具条**没有**「用系统浏览器打开」⇒ 网页里的链接不可能逃到程序外。
  check('工具条 5 颗（后退 / 前进 / 刷新 / 本地文件 / 本地目录）',
    (await web.locator('.wb-btn').count()) === 5,
    `count=${await web.locator('.wb-btn').count()}`)
  check('没有「用系统默认浏览器打开」按钮',
    (await web.locator('.wb-btn[aria-label="用系统默认浏览器打开"]').count()) === 0,
    `count=${await web.locator('.wb-btn[aria-label="用系统默认浏览器打开"]').count()}`)
  check('空态有提示（.wb-note）', (await web.locator('.wb-note').count()) === 1,
    `count=${await web.locator('.wb-note').count()}`)
  check('还没打开页面 ⇒ 没有 iframe', (await web.locator('.wb-frame').count()) === 0,
    `count=${await web.locator('.wb-frame').count()}`)
}

// ================= ⑥b 内置浏览器：多网址 tab + 右键批量关闭 =================
async function testWebTabs(ctx) {
  const { page } = ctx
  console.log('\n⑥b 内置浏览器：网址页签条 + 关闭钮 + 右键批量关闭')
  const web = caseEl(page, 'web')
  check('有网址页签条（.wb-tabs）', (await web.locator('.wb-tabs').count()) === 1,
    `count=${await web.locator('.wb-tabs').count()}`)
  check('有「新建标签页」按钮', (await web.locator('.wb-tab-new').count()) === 1,
    `count=${await web.locator('.wb-tab-new').count()}`)
  for (let i = 0; i < 3; i++) {
    await web.locator('.wb-tab-new').click()
    await page.waitForTimeout(40)
  }
  check('新建后有 3 颗网址 tab', (await web.locator('.wb-tab').count()) === 3,
    `count=${await web.locator('.wb-tab').count()}`)
  check('每颗 tab 都带关闭钮（.wb-tab-x）', (await web.locator('.wb-tab .wb-tab-x').count()) === 3,
    `count=${await web.locator('.wb-tab .wb-tab-x').count()}`)

  await web.locator('.wb-tab').first().click({ button: 'right' })
  await page.waitForTimeout(60)
  const leftItems = await web.locator('.wb-menu-item').allTextContents()
  check('最左的 tab 右键 ⇒ **没有**「关闭左侧标签」', !leftItems.includes('关闭左侧标签'),
    leftItems.join('/'))
  check('最左的 tab 右键 ⇒ 有「关闭右侧标签」', leftItems.includes('关闭右侧标签'),
    leftItems.join('/'))
  check('最左的 tab 右键 ⇒ 有「关闭其他标签」', leftItems.includes('关闭其他标签'),
    leftItems.join('/'))
  await page.keyboard.press('Escape')
  await page.waitForTimeout(60)
  check('Esc ⇒ 菜单关掉', (await web.locator('.wb-tab-menu').count()) === 0,
    `count=${await web.locator('.wb-tab-menu').count()}`)
}

// ================= ⑥c 右键批量关闭真的关对了 =================
async function testWebTabsBulk(ctx) {
  const { page } = ctx
  console.log('\n⑥c 右键批量关闭：关闭其他 / 关闭右侧 / 关闭钮')
  const web = caseEl(page, 'web')
  await web.locator('.wb-tab').nth(1).click({ button: 'right' })
  await page.waitForTimeout(60)
  const midItems = await web.locator('.wb-menu-item').allTextContents()
  check('中间的 tab 右键 ⇒ 有「关闭左侧标签」', midItems.includes('关闭左侧标签'),
    midItems.join('/'))
  check('中间的 tab 右键 ⇒ 有「关闭右侧标签」', midItems.includes('关闭右侧标签'),
    midItems.join('/'))

  await web.locator('.wb-menu-item[data-menu-key="others"]').click()
  await page.waitForTimeout(60)
  check('「关闭其他标签」⇒ 只剩 1 颗', (await web.locator('.wb-tab').count()) === 1,
    `count=${await web.locator('.wb-tab').count()}`)
  check('菜单点完就消失', (await web.locator('.wb-tab-menu').count()) === 0,
    `count=${await web.locator('.wb-tab-menu').count()}`)

  await web.locator('.wb-tab-new').click()
  await page.waitForTimeout(40)
  await web.locator('.wb-tab-new').click()
  await page.waitForTimeout(40)
  await web.locator('.wb-tab').nth(1).click({ button: 'right' })
  await page.waitForTimeout(60)
  await web.locator('.wb-menu-item[data-menu-key="right"]').click()
  await page.waitForTimeout(60)
  check('「关闭右侧标签」⇒ 右边那颗没了', (await web.locator('.wb-tab').count()) === 2,
    `count=${await web.locator('.wb-tab').count()}`)

  await web.locator('.wb-tab .wb-tab-x').first().click()
  await page.waitForTimeout(60)
  check('点关闭钮 ⇒ 关掉那颗', (await web.locator('.wb-tab').count()) === 1,
    `count=${await web.locator('.wb-tab').count()}`)
}

// ================= ⑧ markdown 链接 + 文件查看子 tab =================
// 读 harness 记下的动作序列（MdCase 把每次打开动作写进 data-calls）。
async function mdCalls(md) {
  return JSON.parse((await md.locator('.md-calls').getAttribute('data-calls')) || '[]')
}

// 左键默认动作：网址 → 内置浏览器；本地文件 → 文件查看（路径按文档目录解析成绝对路径）。
async function testMdLinkDefault(ctx) {
  const { page } = ctx
  console.log('\n⑧ markdown 链接：左键默认动作')
  const md = caseEl(page, 'mdlinks')
  const links = md.locator('.md-link')
  check('三个链接都渲染出来了', (await links.count()) === 3, `count=${await links.count()}`)

  await links.nth(0).click()
  await page.waitForTimeout(60)
  let c = await mdCalls(md)
  check('点网址链接 ⇒ 走内置浏览器', c.length === 1 && c[0].act === 'builtin', JSON.stringify(c))
  check('内置浏览器拿到的是原网址', c[0] && c[0].u === 'https://example.com/x', JSON.stringify(c))

  await links.nth(1).click()
  await page.waitForTimeout(60)
  c = await mdCalls(md)
  check('点文件链接 ⇒ 走文件查看', c.length === 2 && c[1].act === 'file', JSON.stringify(c))
  check('文件查看拿到的是绝对路径（按文档目录解析）',
    c[1] && c[1].p === 'C:/proj/doc/b.md', JSON.stringify(c))
}

// 右键菜单：网址给「内置浏览器 / 默认浏览器 / 复制地址」，文件给「文件查看 / 复制地址」；点外面或 Esc 关掉。
async function testMdLinkMenu(ctx) {
  const { page } = ctx
  console.log('\n⑧ markdown 链接：右键菜单')
  const md = caseEl(page, 'mdlinks')
  const links = md.locator('.md-link')

  await links.nth(0).click({ button: 'right' })
  await page.waitForTimeout(80)
  check('右键网址链接 ⇒ 出菜单', (await page.locator('.md-link-menu').count()) === 1,
    `count=${await page.locator('.md-link-menu').count()}`)
  const keys = await page.locator('.md-link-menu-item').evaluateAll((els) => els.map((e) => e.dataset.mdMenu))
  check('网址菜单有「内置浏览器 / 默认浏览器 / 复制地址」',
    JSON.stringify(keys) === JSON.stringify(['builtin', 'external', 'copy']), JSON.stringify(keys))
  await page.locator('.md-link-menu-item[data-md-menu="external"]').click()
  await page.waitForTimeout(60)
  const c = await mdCalls(md)
  check('菜单点「用默认浏览器打开」⇒ 走 external',
    c[c.length - 1] && c[c.length - 1].act === 'external', JSON.stringify(c))
  check('菜单点完就消失', (await page.locator('.md-link-menu').count()) === 0,
    `count=${await page.locator('.md-link-menu').count()}`)

  await links.nth(1).click({ button: 'right' })
  await page.waitForTimeout(80)
  const fkeys = await page.locator('.md-link-menu-item').evaluateAll((els) => els.map((e) => e.dataset.mdMenu))
  check('文件链接菜单是「在文件查看中打开 / 复制地址」',
    JSON.stringify(fkeys) === JSON.stringify(['fileview', 'copy']), JSON.stringify(fkeys))
  await page.keyboard.press('Escape')
  await page.waitForTimeout(60)
  check('Esc ⇒ 菜单关掉', (await page.locator('.md-link-menu').count()) === 0,
    `count=${await page.locator('.md-link-menu').count()}`)
}

// 文件查看子 tab：每个文件一颗 tab、每颗带关闭钮，关掉后剩一颗。
async function testFileViewTabs(ctx) {
  const { page } = ctx
  console.log('\n⑧ 文件查看：子 tab 工具行')
  const fv = caseEl(page, 'fileview')
  check('文件查看有子 tab 工具行', (await fv.locator('.fv-tabs').count()) === 1,
    `count=${await fv.locator('.fv-tabs').count()}`)
  check('子 tab 2 颗（一个文件一个）', (await fv.locator('.fv-tab').count()) === 2,
    `count=${await fv.locator('.fv-tab').count()}`)
  check('每颗子 tab 都有独立关闭钮', (await fv.locator('.fv-tab .fv-tab-x').count()) === 2,
    `count=${await fv.locator('.fv-tab .fv-tab-x').count()}`)
  await fv.locator('.fv-tab .fv-tab-x').first().click()
  await page.waitForTimeout(60)
  check('点关闭钮 ⇒ 关掉那颗', (await fv.locator('.fv-tab').count()) === 1,
    `count=${await fv.locator('.fv-tab').count()}`)
}

// ================= ⑨ 网址 tab 上限 + 页签条换行不滚动 =================
async function testWebTabLimit(ctx) {
  const { page } = ctx
  console.log('\n⑨ 网址 tab：上限 10 + 页签条换行不滚动')
  const web = caseEl(page, 'web')
  // 连点 12 次「+」⇒ 到上限就不该再长（用户 2026-11-01：tab 最多 10 个）。
  for (let i = 0; i < 12; i++) {
    await web.locator('.wb-tab-new').click()
    await page.waitForTimeout(25)
  }
  const n = await web.locator('.wb-tab').count()
  check('tab 数封顶 10（连点 12 次「+」也不多长）', n === 10, `count=${n}`)
  // 把页签条压窄 ⇒ 排不下就该换行，**不能出现横向滚动条**（用户 2026-11-01：那条滚动条太丑）。
  const geo = await web.locator('.wb-tabs').evaluate((el) => {
    el.style.width = '320px'
    const tops = Array.from(el.querySelectorAll('.wb-tab'))
      .map((c) => Math.round(c.getBoundingClientRect().top))
    return {
      wrap: getComputedStyle(el).flexWrap,
      sw: el.scrollWidth,
      cw: el.clientWidth,
      rows: new Set(tops).size,
    }
  })
  check('页签条换行排列（flex-wrap: wrap）', geo.wrap === 'wrap', JSON.stringify(geo))
  check('窄宽度下排成多行（不是挤成一条）', geo.rows >= 2, JSON.stringify(geo))
  check('页签条没有横向滚动条（scrollWidth ≤ clientWidth）', geo.sw <= geo.cw + 1, JSON.stringify(geo))
  await web.locator('.wb-tabs').evaluate((el) => { el.style.width = '' })
}

// ================= ⑦ 源码层防复活 =================
async function testSourceGuard(ctx) {
  console.log('\n⑦ 源码层防复活')
  const fs = await import('fs')
  const read = (p) => fs.readFileSync(path.join(webuiRoot, p), 'utf8')
  const auxTools = read('src/lib/auxTools.js')
  check('lib/auxTools.js 里 AUX_DEFAULT_TOOL = \'steps\'（默认页签真源）',
    /AUX_DEFAULT_TOOL\s*=\s*'steps'/.test(auxTools), '')
  check('lib/auxTools.js 里 AUX_DEFAULT_OPEN 只含 \'steps\'（其余页签默认不显示）',
    /AUX_DEFAULT_OPEN\s*=\s*\['steps'\]/.test(auxTools), '')
  check('lib/auxTools.js 里 AUX_LAUNCHERS 是 7 颗启动器（含任务步骤 + 内置浏览器 + 文件查看）',
    /AUX_LAUNCHERS\s*=\s*\[[^\]]*\]/.test(auxTools) &&
    /AUX_LAUNCHERS\s*=\s*\[[^\]]*'browser'[^\]]*'steps'[^\]]*'feed'[^\]]*'alert'[^\]]*'download'[^\]]*'web'[^\]]*'fileview'[^\]]*\]/.test(auxTools),
    '')
  const appState = read('src/app/useAppState.js')
  check('useAppState.js 用的是常量（useState(AUX_DEFAULT_TOOL)），不是写死字面量',
    /useState\(AUX_DEFAULT_TOOL\)/.test(appState), '')
  check('useAppState.js 从 lib/auxTools.js 取默认页签',
    /from '\.\.\/lib\/auxTools'/.test(appState), '')
  const tokens = read('src/styles/zone/tokens.scss')
  check('tokens.scss 里 --z7-w = 45px', /--z7-w:\s*45px/.test(tokens), '')
  // 🔴 2026-11-01：页签条**不许有横向滚动条** ⇒ 排不下就换行（浏览器页签条 + 文件查看子 tab 条）。
  const auxScss = read('src/styles/bands/auxarea.scss')
  check('.wb-tabs 是换行排列且没有 overflow-x:auto',
    /\.wb-tabs\s*\{[^}]*flex-wrap:\s*wrap/.test(auxScss)
    && !/\.wb-tabs\s*\{[^}]*overflow-x:\s*auto/.test(auxScss), '')
  check('.fv-tabs 是换行排列且没有 overflow-x:auto',
    /\.fv-tabs\s*\{[^}]*flex-wrap:\s*wrap/.test(auxScss)
    && !/\.fv-tabs\s*\{[^}]*overflow-x:\s*auto/.test(auxScss), '')
  const wbLib = read('src/lib/webBrowser.js')
  check('lib/webBrowser.js 里 tab 上限 = 10（页签条最多排两行）',
    /WEB_TAB_MAX\s*=\s*10/.test(wbLib), '')
  const shellC = read('src/styles/bands/shell_c.scss')
  check('shell_c.scss 里 .rb 宽 34px（按钮与轨道同步收窄）',
    /\.rb\s*\{[^}]*width:\s*34px/.test(shellC), '')
  check('shell_c.scss 里 .rail 用 align-items:center（轨道内按钮水平居中）',
    /\.rail\s*\{[^}]*align-items:\s*center/.test(shellC), '')
}

  // favicon / 资源 404 不算 JS 报错
async function testNoJsErrors(ctx) {
  const { pageErrors } = ctx
  const realErrors = pageErrors.filter((e) => !/favicon|Failed to load resource/i.test(e))
  check('页面无 JS 报错', realErrors.length === 0, realErrors.slice(0, 3).join(' | '))
}

async function main() {
  const { server, browser, page, pageErrors } = await openHarness()
  const ctx = { page, pageErrors }

  await testRailWidth(ctx)
  await testButtonsCentered(ctx)
  await testHighlightBar(ctx)
  await testAuxDefaultTab(ctx)
  await testAuxLaunchers(ctx)
  await testLauncherToggle(ctx)
  await testWebBrowser(ctx)
  await testWebTabs(ctx)
  await testWebTabsBulk(ctx)
  await testWebTabLimit(ctx)
  await testMdLinkDefault(ctx)
  await testMdLinkMenu(ctx)
  await testFileViewTabs(ctx)
  await testSourceGuard(ctx)
  await testNoJsErrors(ctx)

  await browser.close()
  await server.close()

  console.log(`\n========== ${pass} passed, ${fail} failed ==========`)
  if (failures.length) { console.log('失败项：\n  - ' + failures.join('\n  - ')) }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error(e); process.exit(2) })

// 起因（用户 2026-10-22 第二轮）：
//   ① 最右侧 rail 区宽度改成 45px，里面的工具按钮左右居中；
//   ② aux-bar 的工具默认显示「任务步骤」。
//
// 用法（在 webui/ 下）：node e2e/railaux.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
