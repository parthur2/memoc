// paste.test.mjs —— Composer 粘贴板链路（playwright）：ctrl+v ⇒ 图片上传成文件 / 文本进 tab，
// tab 可 × 掉，发送时拼出 <filelist> 标签（后端据此自己读文件）。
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
  else { fail++; failures.push(name + (detail ? ' �� ' + detail : '')); console.log('  FAIL  ' + name + (detail ? ' �� ' + detail : '')) }
}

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
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => {
    const t = m.text()
    if (m.type() === 'error' && !/Failed to load resource/.test(t)) pageErrors.push('[console] ' + t)
  })
  await page.goto(`${base}/e2e/paste-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.cin', { timeout: 10000 })
  return { server, browser, page, pageErrors }
}

// 在 textarea 上触发一次粘贴（带纯文本）。
async function pasteText(page, text) {
  await page.evaluate((t) => {
    const ta = document.querySelector('.cin')
    const dt = new DataTransfer()
    dt.setData('text/plain', t)
    ta.dispatchEvent(new ClipboardEvent('paste', { clipboardData: dt, bubbles: true, cancelable: true }))
  }, text)
}

// 在 textarea 上触发一次粘贴（带图片文件）。
async function pasteImage(page, name) {
  await page.evaluate(async (n) => {
    const ta = document.querySelector('.cin')
    const bytes = new Uint8Array([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A])
    const file = new File([bytes], n, { type: 'image/png' })
    const dt = new DataTransfer()
    dt.items.add(file)
    ta.dispatchEvent(new ClipboardEvent('paste', { clipboardData: dt, bubbles: true, cancelable: true }))
  }, name)
}

const tabs = (page) => page.evaluate(() => Array.from(document.querySelectorAll('.catt-item.cpaste')).map((e) => e.textContent.trim()))

// ①② 文本粘贴 ⇒ 文本 tab（不进输入框），再粘一段 ⇒ 编号递增。
async function stepTextPaste(page) {
  await pasteText(page, '粘贴的一段文字')
  await page.waitForTimeout(300)
  const t = await tabs(page)
  check('文本粘贴后出现 1 个粘贴 tab', t.length === 1, JSON.stringify(t))
  check('tab 标签是「文本1」', t[0] === '文本1', JSON.stringify(t))
  const typed = await page.evaluate(() => document.querySelector('.cin').value)
  check('文本粘贴不进输入框（内容在 tab 里）', typed === '', JSON.stringify(typed))
  await pasteText(page, '第二段')
  await page.waitForTimeout(300)
  const t2 = await tabs(page)
  check('第二个文本 tab 编号是「文本2」', t2[1] === '文本2', JSON.stringify(t2))
}

// ③ × 掉一个 tab ⇒ 真没了，且剩下的重新编号（不留空号）。
async function stepRemovePaste(page) {
  await page.click('.catt-item.cpaste .catt-x')
  await page.waitForTimeout(200)
  const after = await tabs(page)
  check('× 掉之后只剩 1 个 tab', after.length === 1, JSON.stringify(after))
  check('删掉文本1 后剩下的重新编号为「文本1」（不留空号）', after[0] === '文本1', JSON.stringify(after))
}

// ④ 图片粘贴 ⇒ 走后端 save_upfile 落盘 ⇒ 图片1 tab。
async function stepImagePaste(page) {
  await pasteImage(page, 'shot.png')
  await page.waitForTimeout(500)
  const calls = await page.evaluate(() => window.__ipcCalls.map((c) => c.cmd))
  check('图片粘贴发起了 save_upfile', calls.includes('save_upfile'), JSON.stringify(calls))
  const saved = await page.evaluate(() => window.__savedFiles)
  check('后端回了一个落盘路径', saved.length === 1 && saved[0].includes('shot.png'), JSON.stringify(saved))
  const afterImg = await tabs(page)
  check('图片 tab 是「图片1」', afterImg.includes('图片1'), JSON.stringify(afterImg))
}

// ⑤ 发送 ⇒ 文本 tab 的内容 + 图片的 <filelist type="img"> 标签。
async function stepSend(page) {
  await page.fill('.cin', '看看这个')
  await page.click('.cbox button.cbtn-send, .cbox .cbar button:last-child').catch(() => {})
  await page.waitForTimeout(400)
  let sent = await page.evaluate(() => window.__sent)
  if (!sent) {
    await page.evaluate(() => {
      const ta = document.querySelector('.cin')
      ta.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true }))
    })
    await page.waitForTimeout(400)
    sent = await page.evaluate(() => window.__sent)
  }
  check('发送有回包', !!sent, JSON.stringify(sent))
  const text = (sent && sent.text) || ''
  check('发送文本里有用户输入', text.includes('看看这个'), text)
  check('发送文本里有粘贴的文本内容', text.includes('第二段'), text)
  check('发送文本里有图片的 <filelist type="img"> 标签',
    text.includes('<filelist type="img" src=') && text.includes('shot.png'), text)
  check('发送后 tab 清空', (await tabs(page)).length === 0, JSON.stringify(await tabs(page)))
}

async function main() {
  const { server, browser, page, pageErrors } = await openHarness()
  try {
    await stepTextPaste(page)
    await stepRemovePaste(page)
    await stepImagePaste(page)
    await stepSend(page)
    check('全程无未捕获 JS 错误', pageErrors.length === 0, pageErrors.join(' | '))
  } finally {
    await browser.close()
    await server.close()
  }

  console.log(`\n== paste.test: ${pass} passed, ${fail} failed ==`)
  if (failures.length) { console.log('失败项：'); failures.forEach((f) => console.log('  - ' + f)) }
  process.exit(fail === 0 ? 0 : 1)
}

main()
