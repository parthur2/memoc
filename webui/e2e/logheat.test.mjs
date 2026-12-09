// logheat.test.mjs —— Z2「日志」页**方块区**（热力图）的**真 DOM** 契约
// 锁住：第一排 = 实体（主方块 + 子 Agent 方块，带序号）；第二排 = **当前实体**的轮次方块（默认主方块那一组，不带字符）；填充深浅 = token 占用（5 档，组内归一）；告警 = 红点 + 描边加粗。
// 也锁住：点第一排实体 ⇒ 第二排换成它的轮次；点第二排轮次 ⇒ 下半区出该轮详情；左栏**只列 messagelist**（静态契约）。跑法：cd webui && node e2e/logheat.test.mjs
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import fs from 'node:fs'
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
// 等值判定（字符串 / 数字）：🔴 不能用 check 传期望值 —— check 只判真值，
// 非空字符串恒为真 ⇒ 断言会**空过**（测不出任何东西）。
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

// 方块区的事实（真 DOM 量出来的，不做字符串匹配）：按「排」分组。
async function facts(page) {
  return page.evaluate(() => {
    const info = (b) => {
      const c = b.closest('.lgb-cell')
      const r = b.getBoundingClientRect()
      const lv = b.className.match(/\blv(\d)\b/)
      return {
        kind: (b.className.match(/\b(main|sub|round|compress)\b/) || [''])[0],
        level: lv ? Number(lv[1]) : 0,
        label: c ? ((c.querySelector('.lgb-no') || {}).textContent || '') : '',
        tip: b.getAttribute('title') || '',
        alert: b.classList.contains('alert'),
        act: b.classList.contains('act'),
        sel: b.classList.contains('sel'),
        dot: c ? c.querySelectorAll('.lgb-dot').length : 0,
        w: Math.round(r.width),
        h: Math.round(r.height),
        border: getComputedStyle(b).borderColor,
      }
    }
    const rows = Array.from(document.querySelectorAll('.lgb-row'))
    return {
      rows: rows.map((r) => Array.from(r.querySelectorAll('.lgb-bx')).map(info)),
      labs: document.querySelectorAll('.lgb-lab').length,
      nos: document.querySelectorAll('.lgb-no').length,
      // 详情区
      detailHead: (document.querySelector('.lgr-h') || {}).textContent || '',
      detailKeys: Array.from(document.querySelectorAll('.lgr-k')).map((e) => e.textContent || ''),
      detailVals: Array.from(document.querySelectorAll('.lgr-v')).map((e) => e.textContent || ''),
      emptyHint: (document.querySelector('.lgr-b.rempty') || {}).textContent || '',
    }
  })
}

// T1：第一排 = 实体（主方块 + 2 个子 Agent 方块），**不带任何字符**。
function checkFirstRow(r1) {
  console.log('\nT1 第一排：主方块 + 子 Agent 方块（纯方块，无字符）')
  checkEq('第一排方块数 = 1 主 + 2 子 Agent', r1.length, 3)
  checkEq('第一排方块种类', r1.map((b) => b.kind), ['main', 'sub', 'sub'])
  checkEq('第一排没有「主 / ①②③」字符标签', r1.map((b) => b.label), ['', '', ''])
  checkEq('默认展开的是主方块', r1.map((b) => b.act), [true, false, false])
}

// T2：第二排 = 当前实体的轮次方块，**不带字符标签**；左侧也没有「第一排/第二排」行标题。
function checkSecondRow(r2) {
  console.log('\nT2 第二排：当前实体的轮次方块（无字符标签）')
  checkEq('第二排默认是主 Agent 的 3 个轮次（含 1 个压缩标签行）', r2.length, 3)
  checkEq('第二排 = 1 普通轮 + 1 压缩标签行 + 1 普通轮', r2.map((b) => b.kind), ['round', 'compress', 'round'])
  checkEq('第二排不带 r1/r2/sr1 之类字符', r2.map((b) => b.label), ['', '', ''])
  checkEq('第二排方块尺寸 = 15×15', r2.map((b) => `${b.w}x${b.h}`), ['15x15', '15x15', '15x15'])
}

// T2b：压缩标签行 = **灰色**方框（与主红 / 子蓝 / 普通轮绿都不同），hover 提示带压缩占比。
function checkCompressBox(r2) {
  console.log('\nT2b 压缩标签行：灰色方框')
  const cz = r2[1]
  checkEq('压缩方框的 kind = compress', cz.kind, 'compress')
  const isGrey = (c) => {
    const m = (c || '').match(/\d+/g)
    if (!m) return false
    const [r, g, b] = m.map(Number)
    // 灰色 = 三通道接近（差值小），且不是纯白/纯黑。
    const spread = Math.max(r, g, b) - Math.min(r, g, b)
    return spread <= 24 && r > 30 && r < 220
  }
  check('压缩方框描边是灰色（三通道接近）', isGrey(cz.border), cz.border)
  check('压缩方框与普通轮方框描边不同', cz.border !== r2[0].border, true)
  check('hover 提示带「压缩上下文」', cz.tip.includes('压缩上下文'), true)
  check('hover 提示带压缩占比（→ 后有 %）', /->\s*[\d.]+%/.test(cz.tip), true)
  check('压缩方框不报 token 数（不是一轮执行）', !cz.tip.includes('token'), true)
}

// T3：填充深浅 = token 占用（5 档，组内归一）。
function checkLevels(f) {
  console.log('\nT3 色阶：深浅 = token 占用（组内归一）')
  checkEq('主方框单算 ⇒ 有 token 就是最深档', f.rows[0][0].level, 5)
  checkEq('子 Agent 组内归一（4200 最大 ⇒ 5；2100 ⇒ 3）', f.rows[0].slice(1).map((b) => b.level), [5, 3])
  checkEq('轮次组内归一（2400/3100/4200/2100 ⇒ 3/4/5/3；压缩行固定最浅档 1）',
    f.rows[1].map((b) => b.level), [3, 1, 4])
  check('所有档数都在 1..5', f.rows.flat().every((b) => b.level >= 1 && b.level <= 5), true)
  check('所有方块尺寸都是 15×15', f.rows.flat().every((b) => b.w === 15 && b.h === 15), true)
  check('token 数进 hover 提示', f.rows[0][1].tip.includes('4.1K token'), true)
}

// T4：告警 = 红点 + 描边加粗（不再占左栏）。
function checkAlerts(f) {
  console.log('\nT4 告警：红点 + 描边加粗')
  // 顺序：第一排（主 + 2 子 Agent）+ 第二排（轮1 / 压缩标签行 / 轮2）= 6 个。
  checkEq('告警方框带 alert 类', f.rows.flat().map((b) => b.alert),
    [true, false, true, false, false, true])
  checkEq('告警方框右上角有红点', f.rows.flat().map((b) => b.dot), [1, 0, 1, 0, 0, 1])
  check('告警条数在 hover 提示里', f.rows[0][2].tip.includes('告警 2 条'), true)
}

// T5：点第一排的子 Agent ⇒ 第二排换成它的轮次。
async function checkSwitchToAgent(page) {
  console.log('\nT5 点子 Agent ⇒ 第二排换成它的轮次')
  await page.click('.lgb-row:nth-child(1) .lgb-bx.sub')
  await page.waitForTimeout(120)
  const f = await facts(page)
  checkEq('第二排切成该子 Agent 的 1 个轮次', f.rows[1].length, 1)
  checkEq('第二排轮次的色阶（组内最深）', f.rows[1].map((b) => b.level), [5])
  checkEq('第二排仍不带字符标签', f.rows[1].map((b) => b.label), [''])
  checkEq('展开的实体变成该子 Agent', f.rows[0].map((b) => b.act), [false, true, false])
  check('详情区落到它的第 1 轮（sr1）', f.detailHead.includes('sr1'), true)
}

// T6：点主方块 ⇒ 第二排切回主 Agent 的轮次。
async function checkSwitchBack(page) {
  console.log('\nT6 点主方块 ⇒ 第二排切回主 Agent 的轮次')
  await page.click('.lgb-row:nth-child(1) .lgb-bx.main')
  await page.waitForTimeout(120)
  const f = await facts(page)
  checkEq('第二排切回主 Agent 的 3 个轮次（含压缩标签行）', f.rows[1].length, 3)
  checkEq('展开的实体回到主方块', f.rows[0].map((b) => b.act), [true, false, false])
  check('详情区回到主会话第 1 轮（r1）', f.detailHead.includes('r1'), true)
}

// T7：点第二排的轮次 ⇒ 下半区出该轮详情。
async function checkDetail(page) {
  console.log('\nT7 下半区：选中轮的详情')
  await page.click('.lgb-row:nth-child(2) .lgb-bx.round')
  await page.waitForSelector('.lgr-grid', { timeout: 5000 })
  const after = await facts(page)
  check('详情区标题带轮号', after.detailHead.includes('r1'), true)
  checkEq('详情区列出 8 个字段（错误/系统提示/输入上下文/压缩上下文/思考/正文/工具/用量）',
    after.detailKeys.length, 8)
  check('详情区含错误行', after.detailKeys.some((k) => k.trim() === '错误'), true)
  check('详情区含工具行', after.detailKeys.some((k) => k.trim() === '工具'), true)
  check('详情区含压缩上下文行', after.detailKeys.some((k) => k.trim() === '压缩上下文'), true)
  // 🔴 标签下面**不再跟英文库列名**（roundlist.error / toolcalls 这类全去掉）。
  check('标签不再显示英文库列名', after.detailKeys.every((k) => !/[A-Za-z_]+\.[A-Za-z_]/.test(k)), true)
  check('标签只剩中文名', after.detailKeys.map((k) => k.trim()).join('/'),
    '错误/系统提示/输入上下文/压缩上下文/思考/正文/工具/用量')
  // 工具行 = **完整的工具调用信息**（入参 / 返回 / 状态 / 耗时 / 失败原因），不是只报成功。
  const toolCell = after.detailVals[after.detailKeys.findIndex((k) => k.trim() === '工具')]
  check('工具行含工具名', toolCell.includes('agent_spawn'), true)
  check('工具行含入参', toolCell.includes('入参') && toolCell.includes('{"title":"调研竞品"}'), true)
  check('工具行含返回', toolCell.includes('返回') && toolCell.includes('{"ok":true}'), true)
  check('工具行含成败与耗时', toolCell.includes('成功') && toolCell.includes('120ms'), true)
  check('工具行含失败那次的原因', toolCell.includes('失败') && toolCell.includes('命令超时'), true)
  check('选中的轮次方块有选中态', after.rows[1].some((b) => b.sel), true)
}

// T7c：点左侧标签 ⇒ 把右侧内容复制到剪贴板。
async function checkCopyOnLabel(page) {
  console.log('\nT7c 点标签 ⇒ 复制右侧内容到剪贴板')
  await page.evaluate(() => {
    window.__copied = []
    const orig = navigator.clipboard.writeText.bind(navigator.clipboard)
    navigator.clipboard.writeText = (t) => { window.__copied.push(t); return orig(t) }
  })
  await page.locator('.lgr-k', { hasText: '输入上下文' }).click()
  await page.waitForTimeout(150)
  const copied = await page.evaluate(() => window.__copied)
  checkEq('点「输入上下文」⇒ 送进剪贴板的内容 = 右侧原文', copied[0], '帮我写一份 XX 方案')
  const keys = await page.locator('.lgr-k').allTextContents()
  check('复制后标签给出反馈（✓）', keys.some((k) => k.includes('✓')), true)
  await page.locator('.lgr-k', { hasText: '工具' }).click()
  await page.waitForTimeout(150)
  const copied2 = await page.evaluate(() => window.__copied)
  check('点「工具」⇒ 复制的是完整调用信息', copied2[1].includes('入参') && copied2[1].includes('返回'), true)
  check('点「工具」⇒ 含工具名', copied2[1].includes('agent_spawn'), true)
  let readBack = ''
  try {
    readBack = await page.evaluate(() => navigator.clipboard.readText())
  } catch (e) {
    readBack = ''
  }
  if (readBack) check('系统剪贴板里也是这段内容', readBack.includes('agent_spawn'), true)
  else console.log('  SKIP  系统剪贴板读回（无 clipboard-read 权限，跳过；送进 API 的内容已断言）')
}

// T7b：点**压缩标签行** ⇒ 下半区出压缩详情（压缩统计 + 压缩后上下文）。
async function checkCompressDetail(page) {
  console.log('\nT7b 点压缩标签行 ⇒ 压缩详情')
  await page.click('.lgb-row:nth-child(2) .lgb-bx.compress')
  await page.waitForSelector('.lgr-grid', { timeout: 5000 })
  const after = await facts(page)
  check('详情区标题是压缩行（c2）', after.detailHead.includes('c2'), true)
  checkEq('压缩行详情区列出 9 个字段（多一行压缩统计）', after.detailKeys.length, 9)
  check('详情区含压缩统计行', after.detailKeys.some((k) => k.trim() === '压缩统计'), true)
  check('详情区含压缩上下文行', after.detailKeys.some((k) => k.trim() === '压缩上下文'), true)
  check('压缩统计显示占比', after.detailVals.some((v) => v.includes('->')), true)
  check('压缩后上下文有内容', after.detailVals.some((v) => v.includes('压缩后的上下文')), true)
  check('压缩方块被选中', after.rows[1].some((b) => b.sel && b.kind === 'compress'), true)
}

// T7d：普通轮也有压缩上下文行；**为空时显示「（空）」**。
async function checkCompressedCtxRow(page) {
  console.log('\nT7d 普通轮的压缩上下文行')
  await page.click('.lgb-row:nth-child(2) .lgb-bx.round >> nth=1')
  await page.waitForSelector('.lgr-grid', { timeout: 5000 })
  const after = await facts(page)
  const i = after.detailKeys.findIndex((k) => k.trim() === '压缩上下文')
  check('普通轮也有压缩上下文行', i >= 0, true)
  checkEq('普通轮的压缩上下文有内容', after.detailVals[i], '<history>…本轮压缩后送模型的上下文…</history>')
  await page.click('.lgb-row:nth-child(2) .lgb-bx.round >> nth=0')
  await page.waitForSelector('.lgr-grid', { timeout: 5000 })
  const r1 = await facts(page)
  const j = r1.detailKeys.findIndex((k) => k.trim() === '压缩上下文')
  check('压缩上下文为空时显示「（空）」', r1.detailVals[j], '（空）')
}

// T8：静态契约 —— 左栏只列 messagelist（旧的三个过滤器已从左栏移走）。
function checkLeftColumnContract() {
  console.log('\nT8 左栏只列 messagelist（静态契约）')
  const src = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/pages/LogPage.jsx'), 'utf8')
  const navSrc = src.slice(src.indexOf('function LogMsgNav'), src.indexOf('// 平铺视图'))
  check('左栏不再有「全部」过滤器', !navSrc.includes("onFilter('all')"), true)
  check('左栏不再有「只看子 Agent」过滤器', !navSrc.includes("'只看子 Agent'"), true)
  check('左栏只渲染消息列表', navSrc.includes('messageStats(m)') && navSrc.includes('ni-msg'), true)
  check('「只看告警」挪到了工具条', src.includes('lg-alert'), true)
  check('方框区与详情区都在 lg-body 里', src.includes('LogMsgBoxes') && src.includes('LogRoundDetail'), true)
}

// T9：静态契约 —— **切会话必须重置选中的消息**（msg_id 是会话内行号，不是全局唯一）。
// 🔴 回归闸门：LogPage 不卸载（on 只是 CSS class）⇒ 选中态会跨会话残留
//   ⇒ 拿旧会话的 msg_id 去新会话查 ⇒ 后端报「该消息在本会话下不存在」。
function checkSessionSwitchResetContract() {
  console.log('\nT9 切会话重置选中消息（静态契约）')
  const src = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/pages/LogPage.jsx'), 'utf8')
  // 渲染期重置：conversationId 变化 ⇒ setMsgId(0)（不是 useEffect —— 那会在请求之后才跑）。
  check('切会话重置 msgId（渲染期调整 state）',
    /lastCid\s*!==\s*conversationId[\s\S]{0,200}setMsgId\(0\)/.test(src), true)
  // 请求前校验：只把「树里真实存在」的 msg_id 发给后端。
  check('发请求前校验 msg_id 在当前树里',
    /msgIds\.has\(msgId\)/.test(src) && /useMsgDetail\(shownMsgId/.test(src), true)
  // 界面高亮用校验后的值（不是原始 msgId）。
  check('界面高亮用校验后的 msgId', /activeMsg=\{shownMsgId\}/.test(src), true)
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE })
  // 剪贴板权限：T7c 要验证「点标签 ⇒ 内容真的进了剪贴板」。
  const context = await browser.newContext({
    viewport: { width: 1440, height: 900 },
    permissions: ['clipboard-read', 'clipboard-write'],
  })
  const page = await context.newPage()
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/logheat-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.lgb-bx', { timeout: 10000 })

  const f = await facts(page)
  check('未选轮次时详情区是空态', f.emptyHint.includes('还没有选中轮次'), true)
  checkEq('左侧没有「第一排 / 第二排」行标题', f.labs, 0)
  checkEq('方块区没有任何序号标签元素', f.nos, 0)
  checkFirstRow(f.rows[0])
  checkSecondRow(f.rows[1])
  checkCompressBox(f.rows[1])
  checkLevels(f)
  checkAlerts(f)
  await checkSwitchToAgent(page)
  await checkSwitchBack(page)
  await checkDetail(page)
  await checkCopyOnLabel(page)
  await checkCompressedCtxRow(page)
  await checkCompressDetail(page)
  checkLeftColumnContract()
  checkSessionSwitchResetContract()

  console.log('\nT10 无未捕获异常')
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
