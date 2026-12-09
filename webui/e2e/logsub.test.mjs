// logsub.test.mjs —— Z2「日志」页**子 Agent 区块**的**真 DOM** 契约
// 锁住：子 Agent 挂在派生它的那一轮之下、轮号空间独立（srN）、告警标记、挂不上的单独一组、
//       以及两个过滤器（只看告警 / 只看子 Agent）。跑法：cd webui && node e2e/logsub.test.mjs
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'path'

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
  return { server, base }
}

// 一个容器里的事实（真 DOM，不做字符串匹配）。
async function facts(page, root) {
  return page.evaluate((sel) => {
    const box = document.querySelector(sel)
    if (!box) return { missing: true }
    const rounds = Array.from(box.querySelectorAll('.lt-round'))
    const sas = Array.from(box.querySelectorAll('.lt-sa'))
    const sars = Array.from(box.querySelectorAll('.lt-sar'))
    return {
      missing: false,
      roundCount: rounds.length,
      // 每个轮次节点下挂了几个子 Agent
      perRoundSubs: rounds.map((r) => r.querySelectorAll('.lt-sa').length),
      saCount: sas.length,
      saIds: sas.map((s) => (s.querySelector('.lt-said') || {}).textContent || ''),
      saTitles: sas.map((s) => (s.querySelector('.lt-satitle') || {}).textContent || ''),
      saStates: sas.map((s) => (s.querySelector('.lt-sast') || {}).textContent || ''),
      saAlert: sas.map((s) => s.classList.contains('alert')),
      // 子 Agent 的轮号（必须是 srN，与主会话的 rN 不同空间）
      sarNos: sars.map((r) => (r.querySelector('.lt-sarno') || {}).textContent || ''),
      // 子 Agent 的轮次里有没有上下文占用百分比
      sarPct: sars.map((r) => (r.querySelector('.lt-pct') || {}).textContent || ''),
      // 挂不上的子 Agent 在「未挂载」组里
      orphanGroup: !!box.querySelector('.lt-sas.orphan'),
      orphanIds: Array.from(box.querySelectorAll('.lt-sas.orphan .lt-said')).map((e) => e.textContent || ''),
      orphanNote: (box.querySelector('.lt-sas.orphan .lt-sash') || {}).textContent || '',
      // 主会话轮号
      mainRoundNos: rounds.map((r) => (r.querySelector('.lt-no') || {}).textContent || ''),
    }
  }, root)
}

// T1：层级树里子 Agent 挂在派生它的那一轮之下。
function checkTree(all) {
  console.log('\nT1 层级树里子 Agent 挂在派生它的那一轮之下')
  check('树渲染出来了', !all.missing)
  check('主会话两轮', all.roundCount, 2)
  check('r2 挂了 1 个子 Agent（agent_invoke 派生的）', all.perRoundSubs[0], 1)
  check('r3 挂了 1 个子 Agent（agent_spawn 派生的）', all.perRoundSubs[1], 1)
  check('子 Agent 卡片总数（树内 2 + 未挂载 1）', all.saCount, 3)
  check('子 Agent 编号', all.saIds.join(','), '#9,#10,#14')
  check('子 Agent 状态词（后端给的 status_text）', all.saStates.join(','), 'done,failed,failed')
  check('失败/告警的子 Agent 标了 alert', all.saAlert.join(','), 'false,true,true')
}

// T2/T3：子 Agent 的轮号空间独立 + 上下文占用 + 挂不上的单独一组。
function checkRoundsAndOrphans(all) {
  console.log('\nT2 子 Agent 的轮号空间独立（srN）+ 上下文占用')
  check('子 Agent 轮号用 sr 前缀', all.sarNos.join(','), 'sr1,sr1')
  check('主会话轮号仍是 rN', all.mainRoundNos.join(','), 'r2,r3')
  check('子 Agent 轮次有上下文占用百分比', all.sarPct[0], '2.66%')
  console.log('\nT3 挂不上的子 Agent 单独一组')
  check('有「未挂载的子 Agent」组', all.orphanGroup, true)
  check('未挂载组里是 #14', all.orphanIds.join(','), '#14')
  check('未挂载组有说明', all.orphanNote.includes('未挂载的子 Agent'), true)
}

// T4/T5：两个过滤器。
function checkFilters(alert, sub) {
  console.log('\nT4 「只看告警」过滤')
  check('告警视图只留有失败的轮次', alert.roundCount, 1)
  check('告警视图里子 Agent 只留告警的那个', alert.saCount, 1)
  check('留下的是 #10（failed）', alert.saIds.join(','), '#10')
  console.log('\nT5 「只看子 Agent」过滤')
  check('子 Agent 视图只留挂了子 Agent 的轮次', sub.roundCount, 2)
  check('子 Agent 视图保留子 Agent 区块', sub.saCount, 2)
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE })
  const page = await browser.newPage({ viewport: { width: 1440, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/logsub-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.lt-round', { timeout: 10000 })

  checkTree(await facts(page, '#all'))
  checkRoundsAndOrphans(await facts(page, '#all'))
  checkFilters(await facts(page, '#alert'), await facts(page, '#subonly'))

  console.log('\nT6 无未捕获异常')
  const realErrors = pageErrors.filter((e) => !/Failed to load resource|404 \(Not Found\)/.test(e))
  check('加载过程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))

  await browser.close()
  await server.close()

  console.log('\n' + '='.repeat(50))
  console.log(`PASS ${pass} / ${pass + fail}`)
  if (fail) {
    console.log('\n失败项：')
    for (const f of failures) console.log('  - ' + f)
    process.exit(1)
  }
  console.log('ALL PASS')
}

main().catch((e) => {
  console.error(e)
  process.exit(1)
})
