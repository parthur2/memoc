// pbdrawer.test.mjs —— 项目浏览「右侧抽屉」（窄档）的**真 DOM** 契约测试（Playwright）
//
// 本文件锁五件事：
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

const EXE = process.env.CHROME_PATH ||
  ''

// 宽档 / 窄档的辅助区宽度（辅助区内容盒 = 宽度 − 左右 padding 8px×2）。
const WIDE_W = 900     // 面板 ≈ 884px  ≥ 500 ⇒ 常驻右列
const NARROW_W = 420   // 面板 ≈ 404px  < 500 ⇒ 抽屉模式

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else { fail++; failures.push(name + (detail ? ' — ' + detail : '')); console.log('  FAIL  ' + name + (detail ? ' — ' + detail : '')) }
}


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
  const page = await browser.newPage({ viewport: { width: 1400, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/pbdrawer-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.pb .pb-tree', { timeout: 10000 })
  // mock 目录已回
  await page.waitForSelector('.pb-tree .trow', { timeout: 10000 })
  const setWidth = async (w) => {
    await page.evaluate((v) => window.__setWidth(v), w)
    // 等宽度探测（轮询 400ms / ResizeObserver）落地
    await page.waitForTimeout(300)
  }
  return { server, browser, page, pageErrors, setWidth }
}

  //   ① 宽档（面板 ≥ 500px）：文件树是**常驻右列**，没有热区、没有抽屉
  // ================= ① 宽档：常驻右列 =================
async function testWideLayout(ctx) {
  const { page, setWidth } = ctx
  console.log('\n① 宽档（面板 ≥ 500px）：文件树是常驻右列')
  await setWidth(WIDE_W)
  const wide = await page.evaluate(() => {
    const pb = document.querySelector('.pb')
    const main = document.querySelector('.pb .pb-main')
    const tree = document.querySelector('.pb .pb-tree')
    const m = main.getBoundingClientRect(), t = tree.getBoundingClientRect()
    return {
      narrowCls: pb.className.includes('pb-narrow'),
      treePos: getComputedStyle(tree).position,
      treeRight: t.right, treeWidth: t.width, treeX: t.left,
      mainRight: m.right, mainWidth: m.width,
      edges: document.querySelectorAll('.pb .pb-edge').length,
      pbWidth: pb.getBoundingClientRect().width,
    }
  })
  check('宽档：没有 pb-narrow 类', !wide.narrowCls, '')
  check('宽档：文件树不是绝对定位（仍是常驻列）', wide.treePos !== 'absolute', wide.treePos)
  check('宽档：树在预览区右边（tree.x > main.x）', wide.treeX > 0 && wide.treeRight > wide.mainRight - 1,
    `treeX=${wide.treeX} mainRight=${wide.mainRight}`)
  check('宽档：没有右缘热区（不需要）', wide.edges === 0, `edges=${wide.edges}`)
  check('宽档：面板宽度 ≥ 500px', wide.pbWidth >= 500, `pbWidth=${wide.pbWidth}`)
}

  //   ② 窄档（面板 < 500px）：文件树变成**绝对定位的浮层**，收起时滑出面板右侧
  //   ③ 窄档下**预览区不被挤压**（浮层不占布局宽度）
  // ================= ② 窄档：树变浮层 =================
async function testNarrowLayout(ctx) {
  const { page, setWidth } = ctx
  console.log('\n② 窄档（面板 < 500px）：文件树变右侧浮层')
  await setWidth(NARROW_W)
  const narrow = await page.evaluate(() => {
    const pb = document.querySelector('.pb')
    const main = document.querySelector('.pb .pb-main')
    const tree = document.querySelector('.pb .pb-tree')
    const edge = document.querySelector('.pb .pb-edge')
    const pbb = pb.getBoundingClientRect(), m = main.getBoundingClientRect()
    const er = edge ? edge.getBoundingClientRect() : null
    return {
      narrowCls: pb.className.includes('pb-narrow'),
      treePos: getComputedStyle(tree).position,
      treeTransform: getComputedStyle(tree).transform,
      treeOpen: tree.className.includes('pb-drawer-open'),
      mainWidth: m.width, pbWidth: pbb.width,
      edges: document.querySelectorAll('.pb .pb-edge').length,
      edgeRight: er ? er.right : -1, edgeWidth: er ? er.width : -1,
      pbRight: pbb.right,
    }
  })
  check('窄档：面板宽度 < 500px', narrow.pbWidth < 500, `pbWidth=${narrow.pbWidth}`)
  check('窄档：有 pb-narrow 类', narrow.narrowCls, '')
  check('窄档：文件树变成绝对定位（浮在预览区之上）', narrow.treePos === 'absolute', narrow.treePos)
  check('窄档：抽屉默认收起（没有 pb-drawer-open）', !narrow.treeOpen, '')
  check('窄档：收起时滑出面板右侧（transform 是 translateX）',
    /matrix/.test(narrow.treeTransform) && narrow.treeTransform !== 'none', narrow.treeTransform)
  check('窄档：预览区不被挤压（占满面板宽）',
    Math.abs(narrow.mainWidth - narrow.pbWidth) <= 2,
    `main=${narrow.mainWidth} pb=${narrow.pbWidth}`)
  check('窄档：右缘热区存在', narrow.edges === 1, `edges=${narrow.edges}`)
  check('窄档：热区贴在面板右缘', Math.abs(narrow.edgeRight - narrow.pbRight) <= 2,
    `edgeRight=${narrow.edgeRight} pbRight=${narrow.pbRight}`)
}

  //   ④ 鼠标移到**右缘热区** ⇒ 抽屉滑出（class 变化）
  // ================= ③ 鼠标移到右缘 ⇒ 抽屉滑出 =================
async function testDrawerHoverOpen(ctx) {
  const { page } = ctx
  console.log('\n③ 鼠标移到右缘 ⇒ 抽屉自动滑出')
  // 🔴 用 dispatchEvent('mouseover') 而不是 hover()：抽屉**开着**时会盖住热区（z-index 6 > 5），
  //    hover() 会一直等「元素可见且不被遮挡」⇒ 前面的断言一红，后面就变成超时崩溃（掩盖真正的失败项）。
  //    React 的 onMouseEnter 由 mouseover/mouseout 合成 ⇒ 派发 mouseover 即可触发。
  await page.dispatchEvent('.pb .pb-edge', 'mouseover')
  await page.waitForTimeout(150)
  const opened = await page.evaluate(() => {
    const tree = document.querySelector('.pb .pb-tree')
    return { open: tree.className.includes('pb-drawer-open'), transform: getComputedStyle(tree).transform }
  })
  check('hover 右缘后抽屉展开（pb-drawer-open）', opened.open, '')
  // 🔴 抽屉有 .18s 滑出过渡 ⇒ 必须等动画**走完**再量 transform（量到中间值是假红）。
  await page.waitForFunction(() => {
    const t = document.querySelector('.pb .pb-tree')
    if (!t) return false
    const m = getComputedStyle(t).transform
    return m === 'none' || /matrix\(1, 0, 0, 1, 0, 0\)/.test(m)
  }, null, { timeout: 3000 }).catch(() => {})
  const settled = await page.evaluate(() => getComputedStyle(document.querySelector('.pb .pb-tree')).transform)
  check('展开后 transform 归零（滑到位）',
    settled === 'none' || /matrix\(1, 0, 0, 1, 0, 0\)/.test(settled), settled)
}

  //   ⑤ **选中打开文件后 ⇒ 抽屉自动收起**
  // ================= ④ 选中打开文件 ⇒ 自动收起 =================
async function testDrawerAutoCollapse(ctx) {
  const { page } = ctx
  console.log('\n④ 选中打开文件 ⇒ 抽屉自动收起')
  await page.click('.pb-tree .trow[data-name="hello.cpp"]')
  await page.waitForTimeout(200)
  const afterOpen = await page.evaluate(() => {
    const tree = document.querySelector('.pb .pb-tree')
    const view = document.querySelector('.pb .pb-view')
    return {
      open: tree.className.includes('pb-drawer-open'),
      viewText: view ? (view.innerText || '').slice(0, 60) : '',
    }
  })
  check('选中文件后抽屉自动收起', !afterOpen.open, '')
  check('文件确实被打开了（预览区有内容）', afterOpen.viewText.includes('hello file content'), afterOpen.viewText)

  // 再次移入右缘应能重新展开（收起只是本次交互结束，不是被锁死）
  await page.dispatchEvent('.pb .pb-edge', 'mouseover')
  await page.waitForTimeout(150)
  const reopen = await page.evaluate(() =>
    document.querySelector('.pb .pb-tree').className.includes('pb-drawer-open'))
  check('收起后还能再 hover 展开（不是一次性）', reopen, '')
}

  //   ＋ 源码层防复活（阈值常量 / 宽度探测三重保障 / 装配点不许丢）
  // ================= ⑤ 源码层防复活 =================
async function testSourceGuard(ctx) {
  console.log('\n⑤ 源码层防复活')
  const fs = await import('fs')
  const read = (p) => fs.readFileSync(path.join(webuiRoot, p), 'utf8')
  const layout = read('src/lib/pbLayout.js')
  check('lib/pbLayout.js 里阈值 PB_DRAWER_MAX_W = 500',
    /PB_DRAWER_MAX_W\s*=\s*500/.test(layout), '')
  const hook = read('src/components/zone/aside/usePbDrawer.js')
  check('usePbDrawer.js 用 PB_DRAWER_MAX_W 判窄档（不写死 500）',
    /PB_DRAWER_MAX_W/.test(hook), '')
  check('usePbDrawer.js 有 ResizeObserver 探测', /ResizeObserver/.test(hook), '')
  check('usePbDrawer.js 有轮询兜底（CEF 不派发 resize）',
    /setInterval/.test(hook) && /POLL_MS/.test(hook), '')
  const comp = read('src/components/zone/aside/ProjectBrowser.jsx')
  check('ProjectBrowser.jsx 挂了 pb-narrow / pb-drawer-open / pb-edge',
    /pb-narrow/.test(comp) && /pb-drawer-open/.test(comp) && /pb-edge/.test(comp), '')
  check('ProjectBrowser.jsx 在选中文件后收起抽屉（closeDrawer）',
    /closeDrawer/.test(comp), '')
  const scss = read('src/styles/bands/pb.scss')
  check('pb.scss 里 .pb-narrow .pb-tree 是绝对定位浮层',
    /\.pb-narrow \.pb-tree\s*\{[^}]*position:\s*absolute/.test(scss), '')
  check('pb.scss 里 .pb-drawer-open 归零 transform',
    /\.pb-drawer-open\s*\{[^}]*translateX\(0\)/.test(scss), '')
}

  // favicon / 资源 404 不算 JS 报错
async function testNoJsErrors(ctx) {
  const { pageErrors } = ctx
  const realErrors = pageErrors.filter((e) => !/favicon|Failed to load resource/i.test(e))
  check('页面无 JS 报错', realErrors.length === 0, realErrors.slice(0, 3).join(' | '))
}

async function main() {
  const { server, browser, page, pageErrors, setWidth } = await openHarness()
  const ctx = { page, setWidth, pageErrors }

  await testWideLayout(ctx)
  await testNarrowLayout(ctx)
  await testDrawerHoverOpen(ctx)
  await testDrawerAutoCollapse(ctx)
  await testSourceGuard(ctx)
  await testNoJsErrors(ctx)

  await browser.close()
  await server.close()

  console.log(`\n========== ${pass} passed, ${fail} failed ==========`)
  if (failures.length) { console.log('失败项：\n  - ' + failures.join('\n  - ')) }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error(e); process.exit(2) })

// 起因（用户 2026-10-22）：「aux-body 宽度如果小于 500px，在项目浏览界面 pb-tree 转成右侧抽屉，
//   选中打开文件后，自动隐藏，鼠标移动到右侧后自动打开抽屉这种效果。」
//
// 用法（在 webui/ 下）：node e2e/pbdrawer.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口；后端通道用 mock。
