// compress.test.mjs —— 「上下文压缩」界面的**真 DOM** 契约测试（Playwright）
//
// 本文件锁三件事：
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'path'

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
    failures.push(name + (detail ? ' — ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? ' — ' + detail : ''))
  }
}

const caseEl = (page, name) => page.locator(`.case[data-case="${name}"]`)

// ① reducer：uipc 的 compress 事件（state=start/end）⇒ compressing 标志起落。
async function testCompressReducer(server) {
  // ---- ① reducer：compress 事件 ⇒ compressing 起落 ----
  // 🔴 必须走 vite 的 ssrLoadModule：源码里的 import 不带扩展名（'./logclassify'），
  //    node 原生 ESM 会报 ERR_MODULE_NOT_FOUND（前端打包器才补扩展名）。
  const { initialRunModel, runReducer } = await server.ssrLoadModule('/src/lib/runmodel.js')
  const s0 = initialRunModel('s1')
  const sStart = runReducer(s0, { type: 'ev', ev: { t: 'compress', state: 'start', label: '正在压缩上下文' } })
  check('①a compress(start) ⇒ compressing=true', sStart.compressing === true, String(sStart.compressing))
  check('①b compress(start) ⇒ 带界面文案', sStart.compressLabel === '正在压缩上下文', sStart.compressLabel)
  const sEnd = runReducer(sStart, { type: 'ev', ev: { t: 'compress', state: 'end', label: '' } })
  check('①c compress(end) ⇒ compressing=false（提示不卡住）', sEnd.compressing === false, String(sEnd.compressing))
  const sIdle = runReducer(sStart, { type: 'ev', ev: { t: 'idle' } })
  check('①d idle ⇒ compressing 复位（崩溃也不卡住）', sIdle.compressing === false, String(sIdle.compressing))
}

// ② 对话区：压缩中才渲染「正在压缩上下文..」，且**居中**（左右留白相等 + flex 居中）。
async function testCompressTip(page) {
  // ---- ② 对话区：压缩中才有提示，且居中 ----
  const on = caseEl(page, 'compress-on')
  const tip = on.locator('.compress-tip')
  check('②a 压缩中：对话区出现 .compress-tip', await tip.count() === 1, `count=${await tip.count()}`)
  if (await tip.count() === 1) {
    const text = ((await tip.innerText()) || '').replace(/\s+/g, ' ').trim()
    check('②b 提示文案 = 正在压缩上下文..', text.includes('正在压缩上下文..'), text)
    const geo = await tip.evaluate((el) => {
      const r = el.getBoundingClientRect()
      const st = getComputedStyle(el)
      const host = el.closest('.wrap')
      const hr = host ? host.getBoundingClientRect() : null
      return {
        justify: st.justifyContent,
        align: st.alignItems,
        left: Math.round(r.left),
        right: Math.round(r.right),
        hostLeft: hr ? Math.round(hr.left) : 0,
        hostRight: hr ? Math.round(hr.right) : 0,
      }
    })
    check('②c 提示横向居中（flex justify-content=center）', geo.justify === 'center', geo.justify)
    check('②d 提示左右留白相等（真居中，不是靠左）',
      Math.abs((geo.left - geo.hostLeft) - (geo.hostRight - geo.right)) <= 2,
      `左=${geo.left - geo.hostLeft} 右=${geo.hostRight - geo.right}`)
  }
  const off = caseEl(page, 'compress-off')
  check('②e 没压缩时：不渲染提示', await off.locator('.compress-tip').count() === 0,
    `count=${await off.locator('.compress-tip').count()}`)
}

// ③ 源码层防复活：压缩提示的 class 名 / 文案不许被改回去。
async function testCompressSource() {
  // ---- ③ 源码层防复活 ----
  const fs = await import('node:fs')
  const conv = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/col/Conv.jsx'), 'utf8')
  check('③a Conv.jsx 保留 compress-tip 类名', /className="compress-tip"/.test(conv))
  check('③b Conv.jsx 保留 compressing 入参', /compressing = false/.test(conv))
  const scss = fs.readFileSync(path.join(webuiRoot, 'src/styles/bands/shell_d.scss'), 'utf8')
  check('③c 样式里 .compress-tip 居中（justify-content:center）',
    /\.compress-tip \{[\s\S]*?justify-content:center/.test(scss))
}

async function main() {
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

  const browser = await chromium.launch({ executablePath: EXE })
  const page = await browser.newPage({ viewport: { width: 1280, height: 820 } })

  try {
    await page.goto(`${base}/e2e/compress-harness.html`, { waitUntil: 'domcontentloaded' })
    await page.waitForTimeout(1200)
    await testCompressReducer(server)
    await testCompressTip(page)
    await testCompressSource()
  } finally {
    await browser.close()
    await server.close()
  }

  console.log(`\n== compress.test: ${pass}/${pass + fail} PASS ==`)
  if (fail) {
    console.log('失败项：')
    failures.forEach((f) => console.log('  - ' + f))
    process.exit(1)
  }
}

main().catch((e) => {
  console.error(e)
  process.exit(1)
})

// 起因（用户 2026-10-24）：① 日志页要有 compressed_ctx 的显示项；② 压缩上下文期间
//   界面要居中显示「正在压缩上下文..」。
//
// 用法（在 webui/ 下）：node e2e/compress.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
