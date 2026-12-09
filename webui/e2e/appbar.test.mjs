// appbar.test.mjs —— AppBar 拖动 / 双击 / 三按钮 的 IPC 契约测试（Playwright）
//
// 回应 D53 用户质疑「为什么不能做测试？playwright不行吗？」—— 能。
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
const cmds = (calls, cmd) => calls.filter(c => c.cmd === cmd)
const parseParams = (c) => { try { return JSON.parse(c.params) } catch (_) { return null } }


  // ---- 1. 起 vite dev server ----
  // 🔴 显式 host:'127.0.0.1'：vite 默认绑 localhost（Windows 上常解析成 IPv6 ::1），
  //    下面用 127.0.0.1 连会 ERR_CONNECTION_REFUSED。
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

// 起 chromium + 打开 harness 页，顺带收集页面 JS 报错
async function openPage(base) {
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/appbar-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.z-appbar', { timeout: 10000 })
  return { browser, page, pageErrors }
}

  // 🔴 不能拍脑袋取 bar 中央横坐标 —— .z-appbar 是 1fr auto 1fr，右列 .z-appbar-r 整个
  //    带 data-no-drag="1"，落在它上面的点不启动拖动（那是设计行为）。这里在 bar 内做
  //    网格扫描，用 elementFromPoint 找出第一个**真·可拖**的坐标，避免测试假阴性。
async function findDragPoint(page) {
  const dragPoint = await page.evaluate(() => {
    const bar = document.querySelector('.z-appbar')
    const r = bar.getBoundingClientRect()
    for (let fx = 0.05; fx <= 0.95; fx += 0.05) {
      for (let fy = 0.3; fy <= 0.7; fy += 0.2) {
        const x = r.left + r.width * fx
        const y = r.top + r.height * fy
        const el = document.elementFromPoint(x, y)
        if (el && !(el.closest && el.closest('[data-no-drag="1"]'))) {
          return { x: Math.round(x), y: Math.round(y), tag: el.className || el.tagName, fx, fy }
        }
      }
    }
    return null
  })
  if (!dragPoint) throw new Error('AppBar 内找不到任何可拖点（data-no-drag 覆盖了整条 bar？）')
  console.log(`可拖点 = (${dragPoint.x}, ${dragPoint.y}) 落在 .${dragPoint.tag} (fx=${dragPoint.fx})`)
  return { cx: dragPoint.x, cy: dragPoint.y }
}

  // ================= T1: mousedown 恰发一条 start_drag（携带按下点） =================
async function testT1Mousedown(ctx) {
  const { page, cx, cy, clear, getCalls } = ctx
  console.log('\nT1 mousedown → 恰 1 条 start_drag（D58 一次性契约，lParam=按下点）')
  await clear()
  await page.mouse.move(cx, cy)
  await page.mouse.down({ button: 'left' })
  await page.waitForTimeout(20)
  let calls = await getCalls()
  const sd1 = cmds(calls, 'start_drag')
  check('mousedown 后恰有 1 条 start_drag', sd1.length === 1, `got ${sd1.length}`)
  const p1 = sd1.length === 1 ? parseParams(sd1[0]) : null
  check('mousedown 不再发 drag_window（D58 退役）', cmds(calls, 'drag_window').length === 0,
    `got ${cmds(calls, 'drag_window').length}`)
  await page.mouse.up()
  await clear()
  // 载荷口径 = screenX/Y **屏幕坐标**（窗口屏幕位置 + 视口偏移常数 + 页面坐标），
  // 正是 WM_NCLBUTTONDOWN 的 lParam 需要的口径。headless 拿不到视口偏移的地面真值
  // （outer==inner 暴露不了 chrome），所以用**仿射断言**：两次按下点的载荷差值必须
  // 精确等于页面坐标差值 —— 证明它是「页面坐标 + 常数」的屏幕口径、差值系数 1
  // （不是累计值、不是页内坐标、没有 DPI 缩放）。这正是 lParam 抓点需要的性质。
  await page.mouse.move(cx + 50, cy)
  await page.mouse.down({ button: 'left' })
  await page.waitForTimeout(20)
  const t1b = await getCalls()
  const sd1b = cmds(t1b, 'start_drag')
  const p2 = sd1b.length === 1 ? parseParams(sd1b[0]) : null
  check('第二次按下同样恰 1 条 start_drag', sd1b.length === 1, `got ${sd1b.length}`)
  check('载荷为屏幕坐标口径（两次按下差值 = 页面坐标差值，系数 1）',
    p1 && p2 && Math.abs((p2.x - p1.x) - 50) <= 1 && Math.abs(p2.y - p1.y) <= 1,
    `p1=${JSON.stringify(p1)} p2=${JSON.stringify(p2)} want dx=50 dy=0`)
  check('载荷坐标为正（屏幕口径，非页内 0 起点巧合）',
    p1 && p1.x > 0 && p1.y > 0, JSON.stringify(p1))
  await page.mouse.up()
  await clear()
}

  // ================= T2: 拖动期间零发包（移动由系统 SC_MOVE 循环接管） =================
  // D58 方案D 的核心契约：前端在拖动段是**哑巴** —— 旧版这里发 5 条 drag_window 增量
  //   （D56 曾因累计口径二次方爆炸），现整条链路已删，mousemove 不得触发任何 IPC。
async function testT2DragSilent(ctx) {
  const { page, cx, cy, clear, getCalls } = ctx
  console.log('\nT2 拖动：5 次 mousemove → 0 条包（系统接管，前端零参与）')
  await page.mouse.move(cx, cy)
  await page.mouse.down({ button: 'left' })
  // 丢掉基点 start_drag，只看移动段
  await clear()
  const steps = [
    [cx + 8, cy + 5], [cx + 16, cy + 10], [cx + 24, cy + 15], [cx + 32, cy + 20], [cx + 40, cy + 25],
  ]
  for (const [x, y] of steps) { await page.mouse.move(x, y); await page.waitForTimeout(4) }
  await page.waitForTimeout(30)
  const calls = await getCalls()
  check(`5 次 mousemove → 0 条 start_drag（一次性语义，不随移动重发）`,
    cmds(calls, 'start_drag').length === 0, `got ${cmds(calls, 'start_drag').length}`)
  check('移动段 0 条 drag_window（退役命令）', cmds(calls, 'drag_window').length === 0,
    `got ${cmds(calls, 'drag_window').length}`)
}

  // ================= T3: mouseup 之后不再发 =================
async function testT3AfterMouseup(ctx) {
  const { page, cx, cy, clear, getCalls } = ctx
  console.log('\nT3 mouseup 后 mousemove 不再发包')
  await page.mouse.up()
  await page.waitForTimeout(20)
  await clear()
  await page.mouse.move(cx + 100, cy + 40)
  await page.mouse.move(cx + 150, cy + 60)
  await page.waitForTimeout(30)
  const calls = await getCalls()
  check('mouseup 后无 start_drag / drag_window',
    cmds(calls, 'start_drag').length === 0 && cmds(calls, 'drag_window').length === 0,
    `start_drag=${cmds(calls, 'start_drag').length}, drag_window=${cmds(calls, 'drag_window').length}`)
}

  // ================= T4: 非左键不抓 =================
async function testT4NonLeftButton(ctx) {
  const { page, cx, cy, clear, getCalls } = ctx
  console.log('\nT4 右键/中键 mousedown 不启动拖动')
  await clear()
  await page.mouse.move(cx, cy)
  await page.mouse.down({ button: 'right' })
  await page.mouse.move(cx + 30, cy + 20)
  await page.waitForTimeout(20)
  await page.mouse.up({ button: 'right' })
  await page.waitForTimeout(20)
  const calls = await getCalls()
  check('右键无 start_drag', cmds(calls, 'start_drag').length === 0, `got ${cmds(calls, 'start_drag').length}`)
}

  // ================= T5: data-no-drag 区域（三按钮）不启动拖动，但 click 正常 =================
async function testT5WindowButtons(ctx) {
  const { page, clear, getCalls } = ctx
  console.log('\nT5 窗体按钮：不拖动 + 各自发自己的命令')
  for (const [label, want] of [['最小化', 'min_window'], ['最大化或还原', 'max_window'],
    ['关闭', 'close_window'], ['隐藏到托盘', 'hide_window']]) {
    await clear()
    const btn = page.locator(`.z-wbtn[aria-label="${label}"]`)
    await btn.click()
    await page.waitForTimeout(30)
    const calls = await getCalls()
    check(`点「${label}」发 ${want}、不发 start_drag`,
      cmds(calls, want).length === 1 && cmds(calls, 'start_drag').length === 0,
      JSON.stringify(calls.map(c => c.cmd)))
  }
}

  // ================= T6: 双击 AppBar 空白区 ⇒ 前端**不**发 max_window（双击归原生层）=================
  // 🔴 契约翻转（2026-11-03）：真机里第一次 mousedown 就进 SC_MOVE 模态循环，mouseup 被吃掉 ⇒ 页面只收到
  //    mousedown、收不到 dblclick ⇒ 双击归原生层（src/window/webview_window.cpp）；前端再发会互相抵消。
async function testT6DblclickMax(ctx) {
  const { page, cx, cy, clear, getCalls } = ctx
  console.log('\nT6 双击标题区 ⇒ 前端不发 max_window（原生层判）')
  await clear()
  await page.mouse.dblclick(cx, cy)
  await page.waitForTimeout(40)
  const calls = await getCalls()
  check('dblclick 不发 max_window（双击归原生层，前端再发会互相抵消）',
    cmds(calls, 'max_window').length === 0, JSON.stringify(calls.map(c => c.cmd)))
  // 双击 = 两次 mousedown → 2 条 start_drag 是预期（无位移的系统循环是 noop，
  // 且必须在 dblclick 的 max_window 之前/之间出现，互不吞并）。
  const dblSD = cmds(calls, 'start_drag')
  check('双击期间 start_drag ≤ 2 且载荷均为正坐标按下点（无位移循环 = noop，不会误移）',
    dblSD.length <= 2 && dblSD.every(c => { const p = parseParams(c); return p && p.x > 0 && p.y > 0 }),
    JSON.stringify(dblSD.map(c => c.params)))
}

  // ================= T7: 双击落在按钮上 → 不额外发 max（按钮自己的 click 已发一次） =================
async function testT7DblclickOnButton(ctx) {
  const { page, clear, getCalls } = ctx
  console.log('\nT7 双击落在非最大化按钮上 → 不因 dblclick 再发 max_window')
  await clear()
  const railBtn = page.locator('.z-appbar-l .z-ibtn')
  await railBtn.dblclick()
  await page.waitForTimeout(40)
  const calls = await getCalls()
  check('双击 rail 切换按钮不发 max_window', cmds(calls, 'max_window').length === 0,
    JSON.stringify(calls.map(c => c.cmd)))
  check('双击 rail 切换按钮不发 start_drag', cmds(calls, 'start_drag').length === 0,
    JSON.stringify(calls.map(c => c.cmd)))
}

  // ================= T8: 拖出 AppBar 边界 —— 前端照样零参与 =================
  // 旧版这里断言"越界后 drag_window 仍在发"（监听挂 window 上）；D58 后拖动段没有
  // 任何前端监听 —— 飞出边界只是系统循环里的普通移动，页面不该发一条包。
async function testT8DragOutOfBar(ctx) {
  const { page, bar, cx, cy, clear, getCalls } = ctx
  console.log('\nT8 拖出 AppBar 边界仍零发包')
  await page.mouse.move(cx, cy)
  await page.mouse.down({ button: 'left' })
  await clear()
  // 飞到 AppBar 下方
  await page.mouse.move(cx, bar.y + bar.height + 60, { steps: 4 })
  await page.waitForTimeout(30)
  const calls = await getCalls()
  check('越界移动段 0 条包（start_drag / drag_window 均 0）',
    cmds(calls, 'start_drag').length === 0 && cmds(calls, 'drag_window').length === 0,
    JSON.stringify(calls.map(c => c.cmd)))
  check('越界段无任何窗口控制命令（min/max/close 也不该被顺带触发）',
    cmds(calls, 'min_window').length === 0 && cmds(calls, 'max_window').length === 0 && cmds(calls, 'close_window').length === 0,
    JSON.stringify(calls.map(c => c.cmd)))
  await page.mouse.up()
  await clear()
}

  // ================= T9: 页面无 JS 报错 =================
async function testT9NoJsError(ctx) {
  const { pageErrors } = ctx
  console.log('\nT9 无 pageerror / console.error')
  const realErrors = pageErrors.filter(e => !/favicon|Failed to load resource/i.test(e))
  check('全程无未捕获 JS 错误', realErrors.length === 0, realErrors.slice(0, 3).join(' | '))
}

// 右列只看非控件区
// 量 bar 内可拖面积占比（D54 口径：非控件空白必须 100% 可拖）
async function measureCoverage(page) {
  return await page.evaluate(() => {
    const bar = document.querySelector('.z-appbar')
    const r = bar.getBoundingClientRect()
    let total = 0, draggable = 0
    const cols = new Map()
    for (let i = 1; i < 40; i++) {
      for (let j = 1; j < 8; j++) {
        const x = r.left + r.width * (i / 40)
        const y = r.top + r.height * (j / 8)
        const el = document.elementFromPoint(x, y)
        total++
        const blocked = el && el.closest && el.closest('[data-no-drag="1"]')
        if (!blocked) draggable++
        if (el) {
          const owner = el.closest('.z-appbar-r') ? 'z-appbar-r(右列)'
            : el.closest('.z-appbar-l') ? 'z-appbar-l(左列)'
            : el.className || el.tagName
          cols.set(owner, (cols.get(owner) || 0) + (blocked ? 0 : 1))
        }
      }
    }
    // 右列里**非按钮**的点（空白填充）必须可拖
    let rightBlank = 0, rightBlankDraggable = 0
    // 全 bar 的**非控件空白**必须可拖（D54 的真正判据）
    let blankTotal = 0, blankDraggable = 0
    for (let i = 1; i < 40; i++) {
      for (let j = 1; j < 8; j++) {
        const x = r.left + r.width * (i / 40)
        const y = r.top + r.height * (j / 8)
        const el = document.elementFromPoint(x, y)
        if (!el) continue
        const isCtl = el.closest && el.closest('button, input, a, kbd, [role="button"]')
        if (!isCtl) {
          blankTotal++
          if (!(el.closest && el.closest('[data-no-drag="1"]'))) blankDraggable++
        }
        if (!el.closest('.z-appbar-r')) continue
        if (isCtl) continue
        rightBlank++
        if (!(el.closest && el.closest('[data-no-drag="1"]'))) rightBlankDraggable++
      }
    }
    return {
      total, draggable, pct: Math.round(draggable / total * 100),
      rightBlank, rightBlankDraggable, cols: [...cols.entries()],
      blank: blankTotal, blankDraggable,
    }
  })
}

  // ================= T10: bar 内可拖面积占比（D54 已修，从探针升级为断言）=================
  // D54：右列 .z-appbar-r 曾整片挂 data-no-drag ⇒ 右半边空白拖不动（实测 67%、右列 0/68）。
  // 现已下放到各按钮本身，断言：可拖面积 ≥ 95%（剩下的 5% = 按钮自身的命中区）。
async function testT10DragArea(ctx) {
  const { page } = ctx
  const coverage = await measureCoverage(page)
  console.log(`\nT10 bar 可拖面积 = ${coverage.draggable}/${coverage.total} = ${coverage.pct}%（含按钮命中区，仅参考）`)
  console.log(`T10 非控件空白区 = ${coverage.blankDraggable}/${coverage.blank}；右列空白 = ${coverage.rightBlankDraggable}/${coverage.rightBlank}`)
  console.log(`T10 分布 = ${JSON.stringify(coverage.cols)}`)
  // 🔴 判据语义：按钮/cmdk/输入框本来就该不可拖（data-no-drag 是对的），所以**不**用总面积百分比
  //    当硬阈值（那会把 cmdk 大按钮算成"缺陷"）。硬断言只有一条：
  //    **标题栏里所有非控件的空白像素必须可拖** —— 这才是 D54 的定义。
  check('非控件空白区 100% 可拖（D54）',
    coverage.blank === 0 || coverage.blankDraggable === coverage.blank,
    `${coverage.blankDraggable}/${coverage.blank}`)
  check('右列非按钮空白区全部可拖（D54）',
    coverage.rightBlank === 0 || coverage.rightBlankDraggable === coverage.rightBlank,
    `${coverage.rightBlankDraggable}/${coverage.rightBlank}`)
}

  // ================= T11: 窗体按钮贴最右侧（D55 + 2026-11-04 托盘按钮）=================
  // D55 根因：grid 1fr auto 1fr 只有 2 个子元素 ⇒ 右列落进 auto 列 ⇒ 按钮没贴 bar 右缘。
  // 🔴 2026-11-04：用户在**关闭按钮右侧**加了「隐藏到托盘」⇒ 最右变成托盘按钮，关闭按钮退到它左边一格。
  async function testT11ButtonsRightEdge(ctx) {
  const { page } = ctx
  console.log('\nT11 窗体按钮贴 bar 最右侧（最右 = 隐藏到托盘）')
  const geo = await page.evaluate(() => {
    const g = (s) => { const e = document.querySelector(s); const b = e.getBoundingClientRect(); return { l: b.left, r: b.right, w: b.width } }
    const bar = g('.z-appbar')
    const close = g('.z-wbtn.close')
    const min = g('.z-wbtn[aria-label="最小化"]')
    const max = g('.z-wbtn[aria-label="最大化或还原"]')
    const tray = g('.z-wbtn[aria-label="隐藏到托盘"]')
    return { barR: bar.r, closeR: close.r, gap: +(bar.r - tray.r).toFixed(1),
      minR: min.r, maxR: max.r, closeL: close.l, trayL: tray.l, trayR: tray.r,
      trayGapToClose: +(tray.l - close.r).toFixed(1),
      maxGapToClose: +(close.l - max.r).toFixed(1), closeW: close.w }
  })
  console.log(`T11 bar右缘=${geo.barR} 托盘右缘=${geo.trayR} 间距=${geo.gap} 托盘↔关闭间隙=${geo.trayGapToClose}（max↔关闭=${geo.maxGapToClose}）`)
  check('最右按钮（隐藏到托盘）右缘 = bar 右缘（间距 ≤ 0.5px）', geo.gap <= 0.5, `gap=${geo.gap}`)
  check('最小化/最大化/关闭/隐藏到托盘 按 x 递增且都贴右列',
    geo.minR < geo.maxR && geo.maxR < geo.closeR && geo.closeR <= geo.trayL,
    JSON.stringify([geo.minR, geo.maxR, geo.closeR, geo.trayL]))
  check('隐藏到托盘 在关闭按钮**右侧**、与其它按钮同间隙（同一排）',
    geo.trayL >= geo.closeR - 0.5 && Math.abs(geo.trayGapToClose - geo.maxGapToClose) <= 0.5,
    `托盘↔关闭=${geo.trayGapToClose}, max↔关闭=${geo.maxGapToClose}`)
}

  // ================= T14: 托盘链路源码契约（后端那半截 + 右键菜单）=================
  // 前端只发一条 hide_window ⇒ 真正干活的是原生层；这里钉住「图标真装上了、双击真能唤回、
  // 右键菜单三项与命令路径、关闭按钮逻辑一个字没动」。
  async function testT14TrayContract(ctx) {
    console.log('\nT14 托盘链路源码契约')
    const fs = await import('fs')
    const repoRoot = path.resolve(webuiRoot, '..')
    const read = (rel) => fs.readFileSync(path.join(repoRoot, rel), 'utf8')
    const tray = read('src/window/window_tray.cpp')
    const trayH = read('src/window/window_tray.h')
    const dispatch = read('src/midware/chat/bridge_dispatch.cpp')
    const shellH = read('src/midware/exec/desktop_shell.h')
    const proc = read('src/window/webview_window_proc.cpp')
    const trayBridge = read('webui/src/lib/trayBridge.js')
    const actions = read('webui/src/app/useAppActions.js')
    check('托盘图标用 Shell_NotifyIcon 装上/卸掉',
      /Shell_NotifyIconW\(NIM_ADD/.test(tray) && /Shell_NotifyIconW\(NIM_DELETE/.test(tray))
    check('双击托盘图标 ⇒ 唤回主界面（WM_LBUTTONDBLCLK）',
      /WM_LBUTTONDBLCLK/.test(tray) && /SW_SHOW/.test(tray) && /SetForegroundWindow/.test(tray))
    const hideBody = /void HideToTray\(HWND owner\) \{([\s\S]*?)\n\}/.exec(tray)
    check('隐藏到托盘只隐藏窗口、不销毁（进程继续跑）',
      /ShowWindow\(owner, SW_HIDE\)/.test(tray) && !!hideBody && !/WM_CLOSE/.test(hideBody[1]))
    check('窗口层把托盘消息转给 WndProc、销毁时卸图标',
      /HandleTrayMessage/.test(proc) && /UninstallTray/.test(proc))
    check('桥命令 hide_window ⇒ NotifyWindowHideToTray',
      /"hide_window"/.test(dispatch) && /NotifyWindowHideToTray/.test(dispatch))
    check('midware 接缝有独立的托盘 sink（不改既有四合一签名）',
      /SetWindowHideToTraySink/.test(shellH) && /NotifyWindowHideToTray/.test(shellH))
    check('关闭按钮逻辑不变（仍走 close_window ⇒ NotifyWindowClose）',
      /"close_window"\)\s*\{\s*handleCloseWindow/.test(dispatch) &&
      /NotifyWindowClose/.test(dispatch))
    check('托盘右键弹菜单用 TrackPopupMenu（不是自制窗口）',
      /TrackPopupMenu/.test(tray) && /WM_RBUTTONUP/.test(tray))
    check('菜单三项逐字是「显示窗口 / 新建任务 / 退出」',
      /L"显示窗口"/.test(tray) && /L"新建任务"/.test(tray) && /L"退出"/.test(tray))
    check('菜单命令走 WM_COMMAND ⇒ 与用户真点菜单同一条路径',
      /WM_COMMAND/.test(proc) && /HandleTrayCommand/.test(proc) &&
      /HandleTrayCommand/.test(trayH))
    check('菜单「新建任务」⇒ 推给前端 window.__memocTrayAction',
      /__memocTrayAction/.test(tray) && /__memocTrayAction/.test(trayBridge))
    check('前端收到「新建任务」⇒ 走 onNewTask（与 Rail ＋新建任务同一条动作）',
      /onTrayAction/.test(actions) && /onNewTask/.test(actions))
    check('菜单「退出」⇒ 真退出（WM_CLOSE ⇒ 窗口销毁 + 进程退出）',
      /kCmdExit[\s\S]{0,240}WM_CLOSE/.test(tray))
  }

  // ================= T12: 60 步连续移动 —— 全程零发包 =================
  // 对应用户"移动平滑"要求：D58 后平滑的来源不再是"IPC 发得够快"，而是
  // 系统 SC_MOVE 循环直接移窗（零 IPC 往返，物理上不可能丢帧）。
async function testT12SixtySteps(ctx) {
  const { page, cx, cy, clear, getCalls } = ctx
  console.log('\nT12 60 步连续移动全程零发包（D58 系统循环语义）')
  await page.mouse.move(cx, cy)
  await page.mouse.down({ button: 'left' })
  await clear()
  const N = 60
  for (let i = 1; i <= N; i++) {
    // 每步 +3px x / +1px y
    await page.mouse.move(cx + i * 3, cy + i)
  }
  await page.waitForTimeout(60)
  const calls = await getCalls()
  // 🔴 防回归：60 步里 start_drag 必须恒 0（一次性语义），drag_window 必须恒 0（退役）。
  check(`60 步移动 → 0 条 start_drag（一次性，不随移动重发）`,
    cmds(calls, 'start_drag').length === 0, `got ${cmds(calls, 'start_drag').length}`)
  check('60 步移动 → 0 条 drag_window（退役命令）',
    cmds(calls, 'drag_window').length === 0, `got ${cmds(calls, 'drag_window').length}`)
  check('60 步期间无任何窗口控制命令（min/max/close 也不发）',
    cmds(calls, 'min_window').length === 0 && cmds(calls, 'max_window').length === 0 && cmds(calls, 'close_window').length === 0,
    JSON.stringify(calls.map(c => c.cmd)))
  await page.mouse.up()
  await clear()
}

  // 防回归主线：**drag_window 这个退役命令全程必须 0 次出现**（T13）——
  //   谁把它加回来，谁就是在重新发明那个爆炸 + 死锁的轮子。
  // ================= T13: 全程防回归 —— 退役命令 drag_window 必须从未出现 =================
async function testT13NoDragWindowEver(ctx) {
  const { seen } = ctx
  console.log('\nT13 全程流水：drag_window 计数必须为 0')
  check('全程 drag_window = 0（D58 退役命令不得复活 —— 复活即 D56 爆炸 / D58 死锁回归）',
    seen.filter(c => c.cmd === 'drag_window').length === 0,
    `got ${seen.filter(c => c.cmd === 'drag_window').length}`)
  check('全程 start_drag 有发出（链路活着）',
    seen.filter(c => c.cmd === 'start_drag').length >= 1,
    `got ${seen.filter(c => c.cmd === 'start_drag').length}`)
}

async function main() {
  const { server, base } = await startServer()
  const { browser, page, pageErrors } = await openPage(base)

  const bar = await page.locator('.z-appbar').boundingBox()
  const clear = () => page.evaluate(() => { window.__ipcCalls = [] })
  // 全程流水账（clear 不影响它）—— T13 用它断言退役命令 drag_window 从未复活。
  const seen = []
  const getCalls = async () => {
    const c = await page.evaluate(() => window.__ipcCalls.map(x => ({ cmd: x.cmd, params: x.params, at: x.at })))
    seen.push(...c)
    return c
  }

  const { cx, cy } = await findDragPoint(page)

  const ctx = { page, bar, cx, cy, clear, getCalls, seen, pageErrors }

  await testT1Mousedown(ctx)
  await testT2DragSilent(ctx)
  await testT3AfterMouseup(ctx)
  await testT4NonLeftButton(ctx)
  await testT5WindowButtons(ctx)
  await testT6DblclickMax(ctx)
  await testT7DblclickOnButton(ctx)
  await testT8DragOutOfBar(ctx)
  await testT9NoJsError(ctx)
  await testT10DragArea(ctx)
  await testT11ButtonsRightEdge(ctx)
  await testT12SixtySteps(ctx)
  await testT13NoDragWindowEver(ctx)
  await testT14TrayContract(ctx)

  await browser.close()
  await server.close()

  console.log(`\n========== ${pass} passed, ${fail} failed ==========`)
  if (failures.length) { console.log('失败项：\n  - ' + failures.join('\n  - ')) }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error(e); process.exit(2) })

// D58 方案D（2026-10-11 拍板）后的分层：
//   · 前端「发哪些 IPC、什么顺序、什么载荷」 = **本文件**（真 Chromium + 合成鼠标事件）。
//     拖动契约 = mousedown **恰好一条** start_drag {x,y=按下点屏幕坐标}，拖动期间**零发包**。
//   · C++「start_drag 后窗体怎么动 / 跨屏」 = 系统 SC_MOVE 模态循环 —— 真机探针验证
//     （见 doc/appbar-drag-test-2026-10-11.md §D58 落地）。旧 _test/window_drag（19 条
//     手写限位断言）已随逐帧方案退役删除：D56 爆炸 / D58 死锁都是手写循环的产物。
//   两头各测一段，中间只剩 bridge_dispatch 的字符串分发（T10 顺带覆盖不到，需真壳）。
//
// 用法（在 webui/ 下）：
//   node e2e/appbar.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
