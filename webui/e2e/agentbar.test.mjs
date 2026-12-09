// agentbar.test.mjs —— 对话页右上角「Agent 工具栏」的**真 DOM** 契约
// 锁住：①方框造型（15×15 圆角方块 + 发光边）②颜色（主 Agent 红 / 子 Agent 蓝）
//      ③运行中才有流动光带、**停止后光带消失** ④选中态 = 填充高亮 ⑤点子 Agent 能切过去。跑法：cd webui && node e2e/agentbar.test.mjs
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'node:path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

// 直接指向本机已缓存的 chromium（不碰 playwright 的版本校验 / 下载）。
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
// 等值判定（🔴 不能用 check 传期望值 —— check 只判真值，非空字符串恒为真 ⇒ 断言空过）。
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

// 工具栏的事实（真 DOM 量出来的）。
async function facts(page) {
  return page.evaluate(() => {
    const boxes = Array.from(document.querySelectorAll('.agbx'))
    const info = (b) => {
      const r = b.getBoundingClientRect()
      const cs = getComputedStyle(b)
      const line = b.querySelector('.agbx-line')
      const lineCs = line ? getComputedStyle(line) : null
      return {
        cls: b.className,
        kind: (b.className.match(/\b(main|sub)\b/) || [''])[0],
        running: b.classList.contains('running'),
        sel: b.classList.contains('sel'),
        title: b.getAttribute('title') || '',
        w: Math.round(r.width),
        h: Math.round(r.height),
        radius: cs.borderRadius,
        bg: cs.backgroundColor,
        // 光带（.agbx-sweep）存在 ⇔ 运行中。
        sweep: !!b.querySelector('.agbx-sweep'),
        lineStroke: lineCs ? lineCs.stroke : '',
        glowStroke: (() => { const g = b.querySelector('.agbx-glow'); return g ? getComputedStyle(g).stroke : '' })(),
        no: (b.querySelector('.agbx-no') || {}).textContent || '',
      }
    }
    return {
      boxes: boxes.map(info),
      sep: document.querySelectorAll('.agbar-sep').length,
      label: (document.querySelector('.agbar') || {}).textContent || '',
      barInTabs: !!document.querySelector('.ae-tabs .agbar'),
    }
  })
}

// T1：方框数量与种类（主 1 + 子 4）。
function checkShape(f) {
  console.log('\nT1 方框：主 Agent 1 个 + 子 Agent 4 个')
  checkEq('方框数 = 5', f.boxes.length, 5)
  checkEq('第一个是主 Agent，其余是子 Agent', f.boxes.map((b) => b.kind), ['main', 'sub', 'sub', 'sub', 'sub'])
  check('所有方框都是 15×15', f.boxes.every((b) => b.w === 15 && b.h === 15), true)
  check('所有方框都是圆角', f.boxes.every((b) => b.radius !== '0px'), true)
  checkEq('主 Agent 与子 Agent 之间有分隔线', f.sep, 1)
  check('工具栏挂在页签行里', f.barInTabs, true)
}

// T2：颜色 —— 主 Agent 红、子 Agent 蓝（与日志页 .lgb-bx 同色）。
function checkColors(f) {
  console.log('\nT2 颜色：主 Agent 红 / 子 Agent 蓝')
  const main = f.boxes[0]
  const sub = f.boxes[1]
  check('主 Agent 的描边是红色系', /^rgb\((\d+), (\d+), (\d+)\)$/.test(main.lineStroke) &&
    Number(main.lineStroke.match(/\d+/g)[0]) > 100 &&
    Number(main.lineStroke.match(/\d+/g)[1]) < 90, true)
  check('子 Agent 的描边是蓝色系（蓝 > 红）', (() => {
    const m = sub.lineStroke.match(/\d+/g).map(Number)
    return m[2] > m[0]
  })(), true)
  check('主 Agent 与子 Agent 颜色不同', main.lineStroke !== sub.lineStroke, true)
}

// T3：运行中才有流动光带；已结束的没有。
function checkRunning(f) {
  console.log('\nT3 运行状态：running 才画光带')
  checkEq('前两个子 Agent 在跑（有光带）', f.boxes.slice(1, 3).map((b) => b.running), [true, true])
  checkEq('后两个已结束（无光带）', f.boxes.slice(3).map((b) => b.running), [false, false])
  checkEq('光带存在性与 running 一致', f.boxes.map((b) => b.sweep), f.boxes.map((b) => b.running))
  check('主 Agent 不画光带', f.boxes[0].sweep === false, true)
}

// T4：选中态 = 填充高亮（用户 2026-10-31 拍板：不要灰色描边）。
function checkSelected(f) {
  console.log('\nT4 选中态：填充高亮')
  checkEq('默认选中主 Agent', f.boxes.map((b) => b.sel), [true, false, false, false, false])
  check('选中方框有背景填充（不是纯透明）', f.boxes[0].bg !== 'rgba(0, 0, 0, 0)', true)
  check('未选中方框没有背景填充', f.boxes[1].bg === 'rgba(0, 0, 0, 0)', true)
}

// T5：点子 Agent ⇒ 选中态切过去。
async function checkSwitch(page) {
  console.log('\nT5 点子 Agent ⇒ 选中态切过去')
  await page.click('.agbx.sub')
  await page.waitForTimeout(120)
  const f = await facts(page)
  checkEq('选中态移到第一个子 Agent', f.boxes.map((b) => b.sel), [false, true, false, false, false])
  check('选中的子 Agent 有背景填充', f.boxes[1].bg !== 'rgba(0, 0, 0, 0)', true)
  check('它的 hover 提示带标题与运行态', f.boxes[1].title.includes('调研竞品') && f.boxes[1].title.includes('运行中'), true)
}

// T6：点主 Agent ⇒ 切回来。
async function checkSwitchBack(page) {
  console.log('\nT6 点主 Agent ⇒ 切回主 Agent')
  await page.click('.agbx.main')
  await page.waitForTimeout(120)
  const f = await facts(page)
  checkEq('选中态回到主 Agent', f.boxes.map((b) => b.sel), [true, false, false, false, false])
}

// T7：序号圈号（子 Agent ①②③④）。
function checkNumbers(f) {
  console.log('\nT7 子 Agent 序号：圈号')
  checkEq('子 Agent 序号是圈号', f.boxes.slice(1).map((b) => b.no), ['①', '②', '③', '④'])
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE })
  const page = await browser.newPage({ viewport: { width: 1440, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/agentbar-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.agbx', { timeout: 10000 })

  const f = await facts(page)
  checkShape(f)
  checkColors(f)
  checkRunning(f)
  checkSelected(f)
  checkNumbers(f)
  await checkSwitch(page)
  await checkSwitchBack(page)

  console.log('\nT8 无未捕获异常')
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
