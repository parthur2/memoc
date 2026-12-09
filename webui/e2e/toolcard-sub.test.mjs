// toolcard-sub.test.mjs —— 调度工具卡（agent_invoke / agent_spawn）+ 子 Agent 节点的**真 DOM** 契约
// 锁用户 2026-10-29 报障两点：①「展开全部」只在调度工具上、且在**卡内入参位置靠左** ②子 Agent 只留 .mb（无 .msg/.mav）
// 跑法：cd webui && node e2e/toolcard-sub.test.mjs；场景清单与踩坑见 test/index.md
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

// 展开全部卡片的展开体（真鼠标点卡头）。
async function openCard(page, index) {
  await page.locator('.tc .tc-head').nth(index).click()
  await page.waitForFunction((i) => {
    const cards = document.querySelectorAll('.tc')
    return !!cards[i] && !!cards[i].querySelector('.tc-body')
  }, index, { timeout: 5000 })
}

// 真 DOM 的父子关系（不是字符串匹配）：卡体区块与调度工具裁剪。
async function domFacts(page) {
  return page.evaluate(() => {
    const cards = Array.from(document.querySelectorAll('.tc'))
    const card = (i) => cards[i]
    const inInner = (i, sel) => {
      const inner = card(i)?.querySelector('.tc-body-inner')
      return !!(inner && inner.querySelector(sel))
    }
    const directChild = (i, sel) => {
      const c = card(i)
      if (!c) return false
      return Array.from(c.children).some((el) => el.matches(sel))
    }
    const sub = document.querySelector('.tc-sub')
    const mb = sub?.querySelector('.mb')
    return {
      count: cards.length,
      invokeHasExpandAllInInner: inInner(0, '.tc-expandall'),
      invokeExpandAllIsDirectChild: directChild(0, '.tc-expandall'),
      fileHasExpandAllInInner: inInner(1, '.tc-expandall'),
      invokeExpandAllText: card(0)?.querySelector('.tc-expandall-btn')?.textContent || '',
      subHasMb: !!mb,
      subHasMsg: !!sub?.querySelector('.msg'),
      subHasMav: !!sub?.querySelector('.mav'),
      subHasRblk: !!mb?.querySelector('.rblk'),
      subHasThink: !!sub?.querySelector('.think'),
      subChildClasses: sub ? Array.from(sub.children).map((el) => el.className) : [],
      // 调度工具（agent_invoke / agent_spawn）：卡体里**没有**「入参」与返回 JSON。
      invokeHasArgs: inInner(0, '.tc-args-details'),
      invokeHasOut: inInner(0, '.tc-text-block'),
      spawnHasArgs: inInner(2, '.tc-args-details'),
      spawnHasOut: inInner(2, '.tc-text-block'),
      fileHasArgs: inInner(1, '.tc-args-details'),
      fileHasOut: inInner(1, '.tc-text-block'),
      // 卡头摘要 = 任务标题（后端出的 target / title）。
      invokeHeadSummary: card(0)?.querySelector('.tc-head-summary')?.textContent || '',
      spawnHeadSummary: card(2)?.querySelector('.tc-head-summary')?.textContent || '',
    }
  })
}

// 卡头三枚徽标（轮数 / 合计 token / 输出速度）与它们相对耗时的位置。
async function domBadgeFacts(page) {
  return page.evaluate(() => {
    const cards = Array.from(document.querySelectorAll('.tc'))
    const head = (i) => cards[i]?.querySelector('.tc-head')
    const txt = (i, sel) => head(i)?.querySelector(sel)?.textContent?.trim() || ''
    // 徽标是否排在耗时（.tc-time）左侧：按 DOM 先后判定。
    const beforeTime = (i) => {
      const h = head(i)
      const time = h?.querySelector('.tc-time')
      const badge = h?.querySelector('.tc-rounds')
      if (!time || !badge) return false
      return !!(time.compareDocumentPosition(badge) & Node.DOCUMENT_POSITION_PRECEDING)
    }
    const subHead = document.querySelector('.tc-sub-head')
    const subTxt = (sel) => subHead?.querySelector(sel)?.textContent?.trim() || ''
    return {
      invokeRounds: txt(0, '.tc-rounds'),
      invokeTokens: txt(0, '.tc-tokens'),
      invokeTps: txt(0, '.tc-tps'),
      spawnRounds: txt(2, '.tc-rounds'),
      spawnTokens: txt(2, '.tc-tokens'),
      spawnTps: txt(2, '.tc-tps'),
      fileHasBadges: !!(head(1)?.querySelector('.tc-rounds, .tc-tokens, .tc-tps')),
      invokeBadgesBeforeTime: beforeTime(0),
      // 子 Agent 自己的头：三枚徽标（各自的值）。
      subRounds: subTxt('.tc-rounds'),
      subTokens: subTxt('.tc-tokens'),
      subTps: subTxt('.tc-tps'),
    }
  })
}

// 「展开全部」在 DOM 里的先后位置与横向对齐（同一批卡的第二次量测）。
async function domExpandFacts(page) {
  return page.evaluate(() => {
    const inner = document.querySelector('.tc .tc-body-inner')
    const btn = inner?.querySelector('.tc-expandall')
    const args = inner?.querySelector('.tc-args-details')
    return {
      // btn 在 args **之后** ⇒ args 的 FOLLOWING 位指向 btn；无 args 时也算在位。
      expandAllAfterArgs: !!(btn && (!args || (args.compareDocumentPosition(btn) & Node.DOCUMENT_POSITION_FOLLOWING))),
      expandAllJustify: btn ? getComputedStyle(btn).justifyContent : '',
    }
  })
}

// T1：「展开全部」的位置与适用范围（f = domFacts + domExpandFacts 的结果）。
function checkExpandAll(f) {
  console.log('\nT1 「展开全部」按钮的位置与适用范围')
  check('agent_invoke 卡的展开体里有「展开全部」', f.invokeHasExpandAllInInner)
  check('「展开全部」不再是 .tc 的直接子级（已进卡内）', !f.invokeExpandAllIsDirectChild)
  check('「展开全部」在卡体末尾（入参区块已隐藏时也在位）', f.expandAllAfterArgs)
  check('「展开全部」靠左（justify-content = flex-start）', f.expandAllJustify === 'flex-start', f.expandAllJustify)
  check('按钮文案是「展开全部」', f.invokeExpandAllText.trim() === '展开全部', f.invokeExpandAllText)
  check('非调度工具（file_write）**没有**「展开全部」', !f.fileHasExpandAllInInner)
}

// T2：子 Agent 的嵌套层级（f = domFacts 的结果）。
function checkSubAgent(f) {
  console.log('\nT2 子 Agent 的嵌套层级')
  check('子 Agent 节点里有 .mb（消息体）', f.subHasMb)
  check('子 Agent 节点里**没有** .msg 外壳', !f.subHasMsg)
  check('子 Agent 节点里**没有** .mav 头像列', !f.subHasMav)
  check('.mb 里有轮次块 .rblk', f.subHasRblk)
  check('子 Agent 的思考块（.think）渲染出来了', f.subHasThink)
  check('子 Agent 节点的子元素只有标题行与 .mb', f.subChildClasses.length === 2 && f.subChildClasses[1] === 'mb',
    JSON.stringify(f.subChildClasses))
}

// T4：调度工具的卡体裁剪 + 卡头标题（f = domFacts 的结果）。
function checkSchedulerCard(f) {
  console.log('\nT4 调度工具卡体裁剪与卡头标题')
  check('agent_invoke 卡里**没有**「入参」区块', !f.invokeHasArgs)
  check('agent_invoke 卡里**没有**返回 JSON', !f.invokeHasOut)
  check('agent_spawn 卡里**没有**「入参」区块', !f.spawnHasArgs)
  check('agent_spawn 卡里**没有**返回 JSON', !f.spawnHasOut)
  // 🔴 2026-11-02 修正过期断言：工具卡的「入参」折叠块已在 93ff77a（去掉入参折叠块与左侧竖条）
  //    整体下线 ⇒ 现在**任何**卡都不该有 .tc-args-details（老断言还在期待普通工具显示它
  //    ⇒ 自 2026-10-31 起这条闸门一直红，是个没人看的过期断言，不是回归）。
  check('非调度工具（file_write）也**没有**「入参」区块（该折叠块已下线）', !f.fileHasArgs)
  check('非调度工具（file_write）的输出照常显示', f.fileHasOut)
  check('agent_invoke 卡头显示任务标题', f.invokeHeadSummary.trim() === '整理测试报告', f.invokeHeadSummary)
  check('agent_spawn 卡头显示任务标题', f.spawnHeadSummary.trim() === '并行三个子 Agent', f.spawnHeadSummary)
}

// T5：调度工具卡头的三枚徽标（轮数 / 合计 token / 输出速度）+ 子 Agent 各自的头徽标。
function checkBadges(f) {
  console.log('\nT5 调度工具卡头的轮次 / token / 速度徽标')
  check('agent_invoke 卡头显示轮数徽标 (r2)', f.invokeRounds === '(r2)', f.invokeRounds)
  check('agent_invoke 卡头显示合计 token 徽标 12.3K tok', f.invokeTokens === '12.3K tok', f.invokeTokens)
  check('agent_invoke 卡头显示输出速度徽标 44.4 tok/s', f.invokeTps === '44.4 tok/s', f.invokeTps)
  check('agent_spawn 卡头显示轮数徽标 (r2)（两个子 Agent 合计）', f.spawnRounds === '(r2)', f.spawnRounds)
  check('agent_spawn 卡头显示合计 token 徽标 4.0K tok', f.spawnTokens === '4.0K tok', f.spawnTokens)
  check('agent_spawn 卡头显示输出速度徽标 45.0 tok/s', f.spawnTps === '45.0 tok/s', f.spawnTps)
  check('徽标排在耗时（.tc-time）左侧', f.invokeBadgesBeforeTime)
  check('非调度工具（file_write）没有这三枚徽标', !f.fileHasBadges)
  check('子 Agent 头显示自己的轮数徽标 (r2)', f.subRounds === '(r2)', f.subRounds)
  check('子 Agent 头显示自己的 token 徽标 12.3K tok', f.subTokens === '12.3K tok', f.subTokens)
  check('子 Agent 头显示自己的速度徽标 44.4 tok/s', f.subTps === '44.4 tok/s', f.subTps)
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/toolcard-sub-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.tc .tc-head', { timeout: 10000 })

  console.log('\nT0 挂载真组件')
  const f0 = await domFacts(page)
  check('三张工具卡都渲染出来', f0.count === 3, 'count=' + f0.count)

  await openCard(page, 0)
  await openCard(page, 1)
  await openCard(page, 2)
  const f = { ...(await domFacts(page)), ...(await domBadgeFacts(page)), ...(await domExpandFacts(page)) }
  checkExpandAll(f)
  checkSubAgent(f)
  checkSchedulerCard(f)
  checkBadges(f)

  console.log('\nT3 无未捕获异常')
  // favicon / 资源 404 不算 JS 报错（与其它 harness 测试同口径）。
  const realErrors = pageErrors.filter((e) => !/Failed to load resource|404 \(Not Found\)/.test(e))
  check('加载与展开过程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))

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
