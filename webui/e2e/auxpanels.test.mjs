// auxpanels.test.mjs —— 右侧辅助面板 + 对话区工具卡的**真 DOM** 契约测试（Playwright）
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
  await page.goto(`${base}/e2e/auxpanels-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.case[data-case="conv-json"] .conv', { timeout: 10000 })
  return { server, browser, page, pageErrors }
}

  //   ① JSON 形态的工具调用**不再平铺进气泡**（折叠成工具调用块；折叠头写工具名）
  // ================= ① JSON 形态的工具调用不再泄到正文 =================
async function testJsonToolCallFolded(ctx) {
  const { page } = ctx
  console.log('\n① JSON 形态工具调用折叠成工具块（不平铺进气泡）')
  const bubble = caseEl(page, 'conv-json').locator('.msg[data-msg-role="assistant"]')
  const bubbleText = await bubble.innerText()
  check('气泡里不再出现裸的 "arguments" 字段名',
    !bubbleText.includes('"arguments"'), bubbleText.replace(/\n/g, ' | ').slice(0, 160))
  check('气泡里不再出现裸的 "name": "shell"',
    !bubbleText.includes('"name": "shell"'), bubbleText.replace(/\n/g, ' | ').slice(0, 160))
  const toolBlk = bubble.locator('.toolblk')
  check('气泡里出现工具调用折叠块（.toolblk）', (await toolBlk.count()) === 1,
    `count=${await toolBlk.count()}`)
  const blkTitle = (await toolBlk.count()) ? (await toolBlk.first().innerText()) : ''
  check('折叠块标题写出了工具名（shell）', blkTitle.includes('shell'), blkTitle)
  check('折叠块默认是收起的（展开体不出现）',
    (await bubble.locator('.toolblk-b').count()) === 0, '')
}

  //   ② 工具卡在 output 为空时仍把**失败原因**显示出来（卡头 + 展开体）
  // ================= ② 工具卡显示失败原因 =================
async function testToolCardError(ctx) {
  const { page } = ctx
  console.log('\n② 工具卡显示失败原因（output 为空也要有话说）')
  const tc = caseEl(page, 'toolcard-err').locator('.tc')
  check('工具卡存在', (await tc.count()) === 1, `count=${await tc.count()}`)
  check('失败态有 tc-failed 类', (await tc.getAttribute('class') || '').includes('tc-failed'),
    await tc.getAttribute('class'))
  const headText = await tc.locator('.tc-head').innerText()
  check('卡头显示失败原因（old_string not found）', headText.includes('old_string not found'), headText)
  check('卡头仍有「失败」徽标', headText.includes('失败'), headText)
  // 展开
  await tc.locator('.tc-head').click()
  await page.waitForTimeout(60)
  const errBlock = tc.locator('.tc-err-block')
  check('展开后有失败原因块（.tc-err-block）', (await errBlock.count()) === 1,
    `count=${await errBlock.count()}`)
  check('失败原因块里是原因原文',
    (await errBlock.count()) ? (await errBlock.first().innerText()).includes('old_string not found') : false,
    (await errBlock.count()) ? await errBlock.first().innerText() : '')
  // 再点收起
  await tc.locator('.tc-head').click()
  await page.waitForTimeout(60)
  check('再点一次收起（展开体消失）', (await tc.locator('.tc-err-block').count()) === 0, '')
}

  //   ③ 右侧「工具调用」**按 round 升序分组**，每组是一张对话区同款工具卡（可展开/收缩）
  // ================= ③ 右侧工具调用按 round 分组 =================
async function testToolFeedByRound(ctx) {
  const { page } = ctx
  console.log('\n③ 右侧「工具调用」按 round 升序分组 + 复用工具卡')
  const feed = caseEl(page, 'toolfeed').locator('.rpart')
  const groups = feed.locator('.rg')
  const groupTexts = await groups.allInnerTexts()
  check('分组标题按轮号升序（第 1 轮 → 第 2 轮）',
    groupTexts.length === 2 && groupTexts[0].includes('1') && groupTexts[1].includes('2'),
    JSON.stringify(groupTexts))
  check('工具卡是对话区同款（.tc）', (await feed.locator('.tc').count()) === 3,
    `count=${await feed.locator('.tc').count()}`)
  const firstTc = feed.locator('.tc').first()
  check('工具卡默认收起（可展开/收缩）', (await firstTc.locator('.tc-body').count()) === 0, '')
  await firstTc.locator('.tc-head').click()
  await page.waitForTimeout(60)
  check('点击后展开（.tc-body 出现）', (await firstTc.locator('.tc-body').count()) === 1, '')
  // 第 1 轮组里两张卡（第 2 步是失败的那张）
  const errCard = feed.locator('.tc.tc-failed')
  check('失败的工具卡在右栏也标成失败', (await errCard.count()) === 1,
    `count=${await errCard.count()}`)
  check('右栏失败卡也带失败原因',
    (await errCard.count()) ? (await errCard.innerText()).includes('old_string not found') : false,
    (await errCard.count()) ? await errCard.innerText() : '')
}

  //   ④ 右侧「警告/错误」每行有**标题**，点击**展开/收缩**内容
  // ================= ④ 警告/错误：标题 + 展开 =================
async function testAlertRowsExpand(ctx) {
  const { page } = ctx
  console.log('\n④ 右侧「警告/错误」每行有标题、点击展开内容')
  const al = caseEl(page, 'alertlog').locator('.rpart')
  // .src 是底部的「来源」说明行，不算告警行 ⇒ 排除
  const rows = al.locator('.al-row:not(.src)')
  check('两行告警', (await rows.count()) === 2, `count=${await rows.count()}`)
  const firstRow = rows.first()
  const rowHead = await firstRow.locator('.al-head').innerText()
  check('告警行有标题（file_edit 失败）', rowHead.includes('file_edit 失败'), rowHead)
  check('告警行默认收起（内容块不出现）', (await firstRow.locator('.al-body').count()) === 0, '')
  await firstRow.locator('.al-head').click()
  await page.waitForTimeout(60)
  check('点击后展开内容块', (await firstRow.locator('.al-body').count()) === 1, '')
  const bodyText = (await firstRow.locator('.al-body').count())
    ? await firstRow.locator('.al-body').innerText() : ''
  check('展开内容是失败原因原文', bodyText.includes('old_string not found'), bodyText)
  await firstRow.locator('.al-head').click()
  await page.waitForTimeout(60)
  check('再点一次收起', (await firstRow.locator('.al-body').count()) === 0, '')
}

  //   ⑤ 源码层防复活（不许把 JSON 识别 / err 字段 / 按 round 分组改回去）
  // ================= ⑤ 源码层防复活 =================
async function testSourceGuard(ctx) {
  console.log('\n⑤ 源码层防复活')
  const fs = await import('fs')
  const read = (p) => fs.readFileSync(path.join(webuiRoot, p), 'utf8')
  const tct = read('src/lib/toolCallText.js')
  check('toolCallText.js 仍认 JSON 形态工具调用（JSON_NAME_KEYS）',
    tct.includes('JSON_NAME_KEYS'), '')
  check('toolCallText.js 的 splitToolCalls 仍合并 XML + JSON 两套片段',
    /collectXmlSpans[\s\S]*scanJsonToolCalls/.test(tct), '')
  const lcl = read('src/lib/logclassify.js')
  check('logclassify.js 的行模型仍带 err（失败原因）', /err:\s*ev\.err/.test(lcl), '')
  const tlr = read('src/lib/toolLogRows.js')
  check('toolLogRows.js 的历史行仍带 errormsg（失败原因）', /err:\s*log\.errormsg/.test(tlr), '')
  check('toolLogRows.js 仍产出告警行（toolLogsToAlertRows）',
    tlr.includes('toolLogsToAlertRows'), '')
  const tf = read('src/components/zone/aside/ToolFeed.jsx')
  check('ToolFeed.jsx 仍按 round 分组（groupCardsByRound）',
    tf.includes('groupCardsByRound'), '')
  check('ToolFeed.jsx 仍复用对话区 ToolCard', tf.includes("from '../col/ToolCard'"), '')
  const scss = read('src/styles/bands/shell_b.scss')
  check('shell_b.scss 里 .al-head / .al-body 样式还在（展开交互有样式）',
    scss.includes('.al-head') && scss.includes('.al-body'), '')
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

  await testJsonToolCallFolded(ctx)
  await testToolCardError(ctx)
  await testToolFeedByRound(ctx)
  await testAlertRowsExpand(ctx)
  await testSourceGuard(ctx)
  await testNoJsErrors(ctx)

  await browser.close()
  await server.close()

  console.log(`\n========== ${pass} passed, ${fail} failed ==========`)
  if (failures.length) { console.log('失败项：\n  - ' + failures.join('\n  - ')) }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error(e); process.exit(2) })

// 起因（用户 2026-10-22 一批需求）：② 工具失败原因要显示 / ③ 原始 tool call JSON 泄到正文
//   / ④ 警告·错误页签改从库取（每行标题 + 点击展开）/ ⑥ 工具调用页签按 round 排序 + 复用工具卡
//
// 用法（在 webui/ 下）：node e2e/auxpanels.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
