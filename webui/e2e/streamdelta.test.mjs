// streamdelta.test.mjs —— 流式增量（正文/思考）落库到**真 DOM** 的契约（真 reducer + 真渲染）
// 锁 2026-11-01 事故的内存面修复：增量文本改分块 + 惰性 join + 未变化的轮次不再重渲染
// 跑法：cd webui && node e2e/streamdelta.test.mjs；场景清单与踩坑见 test/index.md
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import fs from 'fs'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

// 直接指向本机已缓存的 chromium（不走 playwright 的版本校验/下载）
const EXE = process.env.CHROME_PATH ||
  ''

const SID = 's1'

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

// 派一个 action 给真 reducer，并等 React 刷完。
async function dispatch(page, action) {
  await page.evaluate((a) => window.__dispatch(a), action)
  await page.waitForTimeout(50)
}

// 读页面上的状态快照（正文 / 轮块 / DOM 文本）。
async function snapshot(page) {
  return page.evaluate(() => {
    const st = window.__state
    const msg = (st.sessions['s1'] || {}).messages?.[0] || null
    const rounds = (msg && msg.rounds) || []
    const dom = Array.from(document.querySelectorAll('.rblk')).map((el) => ({
      text: el.querySelector('.md')?.textContent || '',
      think: el.querySelector('.think-run')?.textContent || '',
    }))
    return {
      content: msg ? window.__textOf(msg.content) : '',
      reasoning: msg ? window.__textOf(msg.reasoning) : '',
      rounds: rounds.map((b) => ({
        round: b.round,
        text: window.__textOf(b.text),
        reasoning: window.__textOf(b.reasoning),
      })),
      dom,
      chunkCount: msg && msg.content && msg.content.chunks ? msg.content.chunks.length : -1,
    }
  })
}

// T1：建会话 + 建消息。
async function stepCreate(page) {
  console.log('\nT1 建会话 + 建消息')
  await dispatch(page, {
    type: 'create',
    session: { id: SID, title: '', messages: [], typing: false, createdAt: 1, project_id: null },
    makeActive: true,
  })
  await dispatch(page, {
    type: 'appendMessage',
    sid: SID,
    message: { id: 'm1', role: 'assistant', content: '', time: '12:00' },
  })
  const s = await snapshot(page)
  check('消息已建（还没有正文）', s.content === '', JSON.stringify(s.content))
}

// T2/T3：正文增量累加 + 「增量是分块存的」。
async function stepDelta(page) {
  console.log('\nT2 正文增量：逐条 appendDelta 累加到同一条消息')
  await dispatch(page, { type: 'appendDelta', sid: SID, messageId: 'm1', delta: 'Hello ', round: 1 })
  await dispatch(page, { type: 'appendDelta', sid: SID, messageId: 'm1', delta: 'world', round: 1 })
  const s = await snapshot(page)
  check('正文累加正确', s.content === 'Hello world', JSON.stringify(s.content))
  check('轮块正文一致', s.rounds.length === 1 && s.rounds[0].text === 'Hello world',
    JSON.stringify(s.rounds))
  check('DOM 上渲染出正文', s.dom.length === 1 && s.dom[0].text.includes('Hello world'),
    JSON.stringify(s.dom))
  console.log('\nT3 增量是**分块**存的（不是每次拼成一条巨串）')
  check('正文分块数 = 追加次数', s.chunkCount === 2, String(s.chunkCount))
}

// T4：换轮 ⇒ 新的轮块，前面轮块原样保留。
async function stepRound(page) {
  console.log('\nT4 换轮 ⇒ 新的轮块，前面轮块原样保留')
  await dispatch(page, { type: 'appendDelta', sid: SID, messageId: 'm1', delta: '第二轮', round: 2 })
  const s = await snapshot(page)
  check('两个轮块', s.rounds.length === 2, JSON.stringify(s.rounds.map((r) => r.round)))
  check('第一轮正文没被改', s.rounds[0].text === 'Hello world', s.rounds[0].text)
  check('第二轮正文正确', s.rounds[1].text === '第二轮', s.rounds[1].text)
  check('整条正文 = 各轮顺次拼接', s.content === 'Hello world第二轮', JSON.stringify(s.content))
  check('DOM 上渲染出两个轮块', s.dom.length === 2, String(s.dom.length))
}

// T5：思考增量附到同一条消息的 reasoning，且按轮分开。
async function stepReasoning(page) {
  console.log('\nT5 思考增量：附到同一条消息的 reasoning，且按轮分开')
  await dispatch(page, { type: 'appendReasoning', sid: SID, messageId: 'm1', delta: '想一想', round: 1 })
  await dispatch(page, { type: 'appendReasoning', sid: SID, messageId: 'm1', delta: '再想', round: 1 })
  const s = await snapshot(page)
  check('reasoning 累加正确', s.reasoning === '想一想再想', JSON.stringify(s.reasoning))
  check('第一轮思考正确', s.rounds[0].reasoning === '想一想再想', s.rounds[0].reasoning)
  check('思考块渲染出来了（折叠态有预览）', s.dom[0].think.includes('想一想'), JSON.stringify(s.dom[0]))
}

// T6：done 收口（末轮正文被最终稿覆盖，整条正文重算）。
async function stepSettle(page) {
  console.log('\nT6 done 收口：末轮正文被最终稿覆盖，整条正文重算')
  await dispatch(page, { type: 'settleMessage', sid: SID, messageId: 'm1', content: '第二轮最终稿' })
  const s = await snapshot(page)
  check('末轮正文 = 最终稿', s.rounds[1].text === '第二轮最终稿', s.rounds[1].text)
  check('前面轮次原样保留', s.rounds[0].text === 'Hello world', s.rounds[0].text)
  check('整条正文重算正确', s.content === 'Hello world第二轮最终稿', JSON.stringify(s.content))
}

// T7：源码层防复活（口径不能被改回去）。
function stepSource() {
  console.log('\nT7 源码层防复活（口径不能被改回去）')
  const read = (p) => fs.readFileSync(path.join(webuiRoot, p), 'utf8')
  const timeline = read('src/components/shared/ConvTimeline.jsx')
  const md = read('src/components/zone/shared/Markdown.jsx')
  const sessions = read('src/lib/sessions.js')
  const blocks = read('src/lib/roundBlocks.js')
  check('RoundBlock 用 React.memo 包（未变化的轮次不重渲染）',
    /export const RoundBlock = memo\(/.test(timeline))
  check('Markdown 的解析用 useMemo（文本没变就不重解析）',
    /useMemo\(\(\) => parseMarkdown\(text\)/.test(md))
  check('Markdown 的元素树用 useMemo（不重建整棵树）',
    /useMemo\(\(\) => renderBlocks\(/.test(md))
  check('会话 reducer 的正文追加走 pushChunk（不再 `+ delta` 拼巨串）',
    /content: pushChunk\(/.test(sessions) && !/content: msgs\[idx\]\.content \+ delta/.test(sessions))
  check('轮块追加走 pushChunk',
    /\[field\]: pushChunk\(/.test(blocks) && !/\(b\[field\] \|\| ''\) \+ d/.test(blocks))
  check('读点统一走 textOf（思考块 / 工具调用块 / 老口径正文）',
    /textOf\(blk\.text\)/.test(timeline) && /textOf\(blk\.reasoning\)/.test(timeline)
    && /textOf\(m\.content\)/.test(timeline))
}

async function main() {
  const { server, base } = await startServer()
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })

  await page.goto(`${base}/e2e/streamdelta-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForFunction(() => typeof window.__dispatch === 'function', null, { timeout: 10000 })

  await stepCreate(page)
  await stepDelta(page)
  await stepRound(page)
  await stepReasoning(page)
  await stepSettle(page)
  stepSource()

  console.log('\nT8 无未捕获异常')
  const realErrors = pageErrors.filter((e) => !/Failed to load resource|404 \(Not Found\)/.test(e))
  check('整个流式过程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))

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
