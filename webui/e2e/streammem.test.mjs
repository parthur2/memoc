// streammem.test.mjs —— **流式增量**的内存/耗时测量（真 reducer + 真渲染）
// 锁 2026-11-01 事故的根因：长会话流式输出时渲染进程被推到 2.8GB ⇒ 被系统回收。
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

// 口径：M 个轮次 × 每轮 D 个增量 × 每增量 S 字节 ⇒ 模拟「边跑边渲染」的真实负载，
//      量**渲染耗时**（O(n²) 的直接体现）、**JS 堆**、**DOM 节点数**。
// 环境变量：ROUNDS(轮数) DELTAS(每轮增量数) CHUNK(每增量字节) STRICT(1=断言) MAX_MS(耗时上限)
// 🔴 harness 不 import lib/chunkText ⇒ 同一份文件能在「修复前/修复后」两棵树上跑（真 A/B）。

const EXE = process.env.CHROME_PATH ||
  ''

const ROUNDS = Number(process.env.ROUNDS || 12)
const DELTAS = Number(process.env.DELTAS || 60)
const CHUNK = Number(process.env.CHUNK || 8192)
const STRICT = process.env.STRICT !== '0'
// 耗时上限（ms）：修复后实测 12.9s（单跑）/ 18.1s（整条 L2 链里，有别的负载）；
// **修复前是 33.0s（单跑）/ ~46s（链里）** ⇒ 上限 30s 能把「二次复杂度回来了」当场抓住，又留得住余量。
const MAX_MS = Number(process.env.MAX_MS || 30000)
// JS 堆上限（MB）：**只兜「爆炸式增长」**，不是精确水位（读数含未回收的垃圾，波动大）。
const MAX_HEAP_MB = Number(process.env.MAX_HEAP_MB || 900)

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

// 在**页面里**跑整段流式（每个增量一个宏任务 ⇒ 每个增量一次真实渲染）。
async function streamAll(page, rounds, deltas, chunk) {
  return page.evaluate(async ({ rounds, deltas, chunk }) => {
    const SID = 's1'
    const MID = 'm1'
    // 顺序不能错：先建会话（create），再挂消息（appendMessage），最后才是增量。
    window.__dispatch({
      type: 'create',
      session: { id: SID, title: '', messages: [], typing: false, createdAt: 1, project_id: null },
      makeActive: true,
    })
    await new Promise((r) => setTimeout(r, 30))
    window.__dispatch({
      type: 'appendMessage',
      sid: SID,
      message: { id: MID, role: 'assistant', content: '', time: '12:00' },
    })
    await new Promise((r) => setTimeout(r, 30))
    const piece = 'x'.repeat(chunk)
    const t0 = performance.now()
    let dispatched = 0
    for (let r = 1; r <= rounds; r++) {
      for (let d = 0; d < deltas; d++) {
        window.__dispatch({ type: 'appendDelta', sid: SID, messageId: MID, delta: piece, round: r })
        dispatched++
        // 每个增量单独一个宏任务 ⇒ React 每个增量刷一次（真实流式就是这样）。
        await new Promise((res) => setTimeout(res, 0))
      }
    }
    const t1 = performance.now()
    const st = window.__state
    const msg = (st.sessions[SID] || {}).messages?.[0] || null
    const rounds_ = (msg && msg.rounds) || []
    const totalChars = rounds_.reduce((a, b) => a + window.__readText(b.text).length + window.__readText(b.reasoning).length, 0)
    const mem = performance.memory || null
    return {
      ms: Math.round(t1 - t0),
      dispatched,
      roundCount: rounds_.length,
      totalChars,
      heapMB: mem ? Math.round(mem.usedJSHeapSize / 1048576) : null,
      domNodes: document.querySelectorAll('*').length,
    }
  }, { rounds, deltas, chunk })
}

async function main() {
  console.log(`=== 流式增量内存测量（${ROUNDS} 轮 × ${DELTAS} 增量 × ${CHUNK}B）===`)
  const { server, base } = await startServer()
  const browser = await chromium.launch({
    executablePath: EXE,
    headless: true,
    args: ['--enable-precise-memory-info', '--js-flags=--expose-gc'],
  })
  try {
    const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
    const pageErrors = []
    const notFound = []
    page.on('pageerror', (e) => pageErrors.push(String(e)))
    page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })
    page.on('response', (r) => { if (r.status() === 404) notFound.push(r.url()) })

    await page.goto(`${base}/e2e/streammem-harness.html`, { waitUntil: 'networkidle' })
    await page.waitForFunction(() => typeof window.__dispatch === 'function', null, { timeout: 20000 })

    const r = await streamAll(page, ROUNDS, DELTAS, CHUNK)
    console.log('  结果:', JSON.stringify(r))

    check('增量全部派发完成', r.dispatched === ROUNDS * DELTAS, `dispatched=${r.dispatched}`)
    check('轮次都建出来了', r.roundCount >= ROUNDS, `rounds=${r.roundCount}`)
    check('正文总字数正确', r.totalChars >= ROUNDS * DELTAS * CHUNK,
      `totalChars=${r.totalChars} 期望>=${ROUNDS * DELTAS * CHUNK}`)
    check('无未捕获异常', pageErrors.length === 0, pageErrors.slice(0, 2).join(' | '))
    if (notFound.length) console.log('  (404 资源: ' + notFound.slice(0, 3).join(', ') + ')')

    if (STRICT) {
      check('渲染耗时在上限内（O(n²) 已断）', r.ms <= MAX_MS, `ms=${r.ms} 上限=${MAX_MS}`)
      if (r.heapMB !== null) {
        check('JS 堆在上限内（无只增不减）', r.heapMB <= MAX_HEAP_MB, `heapMB=${r.heapMB} 上限=${MAX_HEAP_MB}`)
      }
    }

    console.log(`\nSUMMARY_ROUNDS=${ROUNDS} DELTAS=${DELTAS} CHUNK=${CHUNK} ` +
      `MS=${r.ms} HEAP_MB=${r.heapMB} DOM_NODES=${r.domNodes} ROUNDS_BUILT=${r.roundCount} ` +
      `CHARS=${r.totalChars} PASS=${pass} FAIL=${fail}`)
  } finally {
    await browser.close()
    await server.close()
  }
  console.log(`\n${pass} PASS / ${fail} FAIL`)
  if (fail) {
    console.log('失败项:')
    failures.forEach((f) => console.log('  - ' + f))
  }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error(e); process.exit(2) })
