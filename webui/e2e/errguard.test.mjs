// errguard.test.mjs —— 错误边界（白屏止血）+ Composer 发送路径（d is not a function）的真组件 e2e。
// 挂真组件：ErrorBoundary（components/shared）与 Composer（components/zone/col），不复制渲染逻辑。
// 🔴 背景（用户 2026-11-02 报障清单）：P0 白屏 = React 提交期抛错 ⇒ 整树卸载（没有 ErrorBoundary）；P1 Enter 报「d is not a function」= Composer 的 ctx 白名单漏 onImagesChange / onAttachmentsChange。
import { createServer } from 'vite'
import { chromium } from 'playwright-core'
import { fileURLToPath } from 'url'
import fs from 'fs'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

const EXE = process.env.CHROME_PATH ||
  ''

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass += 1; console.log('  PASS  ' + name) }
  else {
    fail += 1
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
  console.log(`vite dev @ ${base}`)
  return { server, base }
}

async function openPage(base) {
  const browser = await chromium.launch({ executablePath: EXE, headless: true })
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => { if (m.type() === 'error') pageErrors.push('[console] ' + m.text()) })
  await page.goto(`${base}/e2e/errguard-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.err-guard', { timeout: 10000 })
  return { browser, page, pageErrors }
}

// ============ T1~T6 错误边界：出错只降级本区域 ============
async function testBoundary(page) {
  console.log('\n① 错误边界：区域出错只降级本区域（不再整树卸载 = 白屏）')
  const guard = page.locator('.err-guard')
  check('边界内出错 ⇒ 兜底面板出现', await guard.count() === 2)
  const first = page.locator('.err-guard').first()
  check('兜底面板有 role=alert', await first.getAttribute('role') === 'alert')
  const title = await page.locator('.err-guard-t').first().innerText()
  check('兜底面板写明是哪个区域', title.indexOf('测试区') >= 0, title)
  const msg = await page.locator('.err-guard-m').first().innerText()
  check('兜底面板带上错误摘要', msg.indexOf('故意炸的') >= 0, msg)
  const outside = page.locator('.outside')
  check('边界外的兄弟内容还在（不是整树卸载）', await outside.count() === 1 && await outside.isVisible())
  const btns = page.locator('.err-guard-a button')
  check('兜底面板有「重试 / 重载页面」两个出口', await btns.count() === 4)

  // 解除「必炸」后点重试 ⇒ 子树挂回来（重试真的有用，不是死按钮）。
  await page.evaluate(() => window.__harness.unarm())
  await page.locator('.err-guard-a button').first().click()
  await page.waitForTimeout(300)
  check('点「重试」⇒ 子树重新挂载', await page.locator('.ok-box').count() === 1)
  check('重试成功后那个兜底面板消失', await page.locator('.err-guard').count() === 1)

  // 边界 B：resetKey 变了 ⇒ 自动恢复（不用点按钮）。
  await page.evaluate(() => window.__harness.unarmB())
  await page.waitForTimeout(300)
  check('resetKey 变化 ⇒ 自动恢复（不用手点）', await page.locator('.err-guard').count() === 0)
  check('两个子树都恢复渲染', await page.locator('.ok-box').count() === 2)
}

// ============ T6~T8 Composer：Enter 发送路径 ============
async function testComposerSend(page) {
  console.log('\n② Composer：Enter 发送路径（d is not a function 的回归点）')
  const ta = page.locator('textarea.cin')
  check('真 Composer 挂上了（有输入框）', await ta.count() === 1)
  const before = await page.evaluate(() => window.__harness.calls())
  await ta.click()
  await ta.press('Enter')
  await page.waitForTimeout(300)
  const after = await page.evaluate(() => window.__harness.calls())
  check('Enter ⇒ onSend 被调用一次', after.send === before.send + 1, `send ${before.send}→${after.send}`)
  // 🔴 附件不再由前端读内容内联（那样 PNG 会变成一屏乱码）：只发 <filelist src=...> 标签，后端自己读。
  check('onSend 拿到输入框里的文本 + 附件的 <filelist> 标签（内容由后端读）',
    after.lastText.includes('测试文本') && after.lastText.includes('<filelist src="C:/tmp/x.txt">'),
    after.lastText)
  // 🔴 这两条就是漏字段时报错的那两行（ctx.onImagesChange / ctx.onAttachmentsChange 是 undefined）。
  check('Enter 后图片被清空（onImagesChange 被调用）',
    after.images === before.images + 1, `images ${before.images}→${after.images}`)
  check('Enter 后附件被清空（onAttachmentsChange 被调用）',
    after.attachments === before.attachments + 1, `attachments ${before.attachments}→${after.attachments}`)
}

// ============ T9 复制不留残骸 ============
async function testClipboardCleanup(page) {
  console.log('\n③ 复制回落通道：异常时也不留残骸')
  const left = await page.evaluate(async () => {
    const mod = await import('/src/lib/clipboard.js')
    await mod.copyText('复制测试')
    return document.body.querySelectorAll('textarea:not(.cin)').length
  })
  check('复制后 body 里不留临时 textarea', left === 0, `left=${left}`)
}

// ============ T10 三个边界挂载点（源码层）============
function testMountPoints() {
  console.log('\n④ 边界挂载点（源码层：根级 / 会话区 / 预览区）')
  const read = (rel) => fs.readFileSync(path.join(webuiRoot, rel), 'utf8')
  const main = read('src/main.jsx')
  check('根级边界挂在 App 外（main.jsx）', /ErrorBoundary[\s\S]*<App\s*\/>/.test(main))
  const conv = read('src/components/zone/col/Conv.jsx')
  check('会话区边界挂在对话内容外（Conv.jsx）', conv.indexOf('<ErrorBoundary label="对话区"') >= 0)
  const pb = read('src/components/zone/aside/PBPreview.jsx')
  check('预览区边界挂在文件预览里（PBPreview.jsx）', pb.indexOf('<ErrorBoundary label="文件预览"') >= 0)
  const clip = read('src/lib/clipboard.js')
  check('剪贴板回落通道用 finally 收尾（不留残骸）', clip.indexOf('finally') >= 0)
}

async function main() {
  const { server, base } = await startServer()
  try {
    const { browser, page, pageErrors } = await openPage(base)
    try {
      await testBoundary(page)
      await testComposerSend(page)
      await testClipboardCleanup(page)
      testMountPoints()
      // 故意炸的那次（React 自己的报错文案 + 边界的 console.error）要排除掉，其余异常一律算红。
      const realErrors = pageErrors.filter((e) =>
        !/故意炸的|MaybeBoom|The above error occurred|error-boundary|favicon|Failed to load resource/i.test(e))
      check('除故意炸的那次外，全程无未捕获异常', realErrors.length === 0, realErrors.join(' | '))
    } finally {
      await browser.close()
    }
  } finally {
    await server.close()
  }
  console.log(`\n${fail === 0 ? 'PASS' : 'FAIL'}  errguard: ${pass} 通过 / ${fail} 失败`)
  if (fail) { failures.forEach((f) => console.log('  - ' + f)); process.exit(1) }
  process.exit(0)
}

main().catch((e) => { console.error(e); process.exit(1) })
