// modelendpoint.test.mjs —— 模型管理「端点路径」保存链路的 IPC 契约测试（Playwright）
// 锁死三件事：① 下拉里能看到该供应商已落库的端点（现有列表）；② 选了别的路径 ⇒ 保存必须发
// endpoint_save 且带用户选的那条 + is_default=1；③ 自定义路径同样要落库（别只在下拉里生效）。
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
const cmds = (calls, cmd) => calls.filter((c) => c.cmd === cmd)
// harness 里的 params 已经是对象；若是字符串再解一次（两种形态都认）
const parseParams = (c) => {
  if (c.params && typeof c.params === 'object') return c.params
  try { return JSON.parse(c.params) } catch (_) { return null }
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
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } })
  const pageErrors = []
  page.on('pageerror', (e) => pageErrors.push(String(e)))
  page.on('console', (m) => {
    const t = m.text()
    if (m.type() === 'error' && !/Failed to load resource/.test(t)) pageErrors.push('[console] ' + t)
  })
  await page.goto(`${base}/e2e/modelendpoint-harness.html`, { waitUntil: 'networkidle' })
  await page.waitForSelector('.sd-provider-item', { timeout: 10000 })
  const getCalls = () => page.evaluate(() => window.__ipcCalls.map((x) => ({ cmd: x.cmd, params: x.params })))
  return { server, browser, page, pageErrors, getCalls }
}

// 端点下拉：用「端点路径」这个 label 定位，而不是写死 class ——
// 这样即使实现改了 class，断言仍落在**行为**上（而不是「找不到元素」）。
const endpointSelect = (page) => page.locator('.sd-form-field:has(label:text-is("端点路径")) select')

// 选中左栏的供应商，等右栏表单渲染出来
async function openProvider(ctx) {
  const { page } = ctx
  await page.locator('.sd-provider-item').first().click()
  await page.waitForSelector('.sd-form-field:has(label:text-is("端点路径")) select', { timeout: 5000 })
}

async function endpointOptions(ctx) {
  const { page } = ctx
  return endpointSelect(page).locator('option').evaluateAll((els) => els.map((e) => e.value))
}

async function saveAndReadEndpointSaves(ctx) {
  const { page, getCalls } = ctx
  await page.locator('.sd-btn-success', { hasText: '保存并添加' }).click()
  await page.waitForTimeout(300)
  const calls = await getCalls()
  return cmds(calls, 'endpoint_save').map((c) => (parseParams(c) || {}).endpoint || {})
}

// ================= T1: 端点下拉里能看到「现有端点」 =================
async function testSavedEndpointsListed(ctx) {
  const { page } = ctx
  console.log('\nT1 打开已有供应商 ⇒ 端点下拉里能看到已落库的端点')
  await openProvider(ctx)
  const opts = await endpointOptions(ctx)
  check('下拉含库里的默认端点 /v1/chat/completions', opts.includes('/v1/chat/completions'), JSON.stringify(opts))
  const group = await endpointSelect(page).locator('optgroup[label="现有端点"]').count()
  check('有「现有端点」分组', group === 1, `groups=${group}`)
  const value = await endpointSelect(page).inputValue()
  check('选中项 = 库里的默认端点', value === '/v1/chat/completions', `got "${value}"`)
}

// ================= T2: 选了别的路径 ⇒ 保存必须落库 =================
async function testSelectPathPersists(ctx) {
  const { page } = ctx
  console.log('\nT2 下拉里选 /chat/completions ⇒ 保存要发 endpoint_save（is_default=1）')
  await endpointSelect(page).selectOption('/chat/completions')
  const rows = await saveAndReadEndpointSaves(ctx)
  const hit = rows.find((e) => e.path === '/chat/completions')
  check('endpoint_save 带上了用户选的那条路径', !!hit, JSON.stringify(rows))
  check('该条 is_default=1', !!hit && hit.is_default === 1, JSON.stringify(hit))
  check('provider_id 指向当前供应商', !!hit && hit.provider_id === 4, JSON.stringify(hit))
}

// ================= T3: 自定义路径也要落库 =================
async function testCustomPathPersists(ctx) {
  const { page } = ctx
  console.log('\nT3 自定义路径 ⇒ 保存要发 endpoint_save（带自定义内容）')
  await endpointSelect(page).selectOption('__custom__')
  await page.waitForSelector('.sd-input-mt', { timeout: 3000 })
  await page.locator('.sd-input-mt').fill('/x/chat/completions')
  const rows = await saveAndReadEndpointSaves(ctx)
  const hit = rows.find((e) => e.path === '/x/chat/completions')
  check('endpoint_save 带上了自定义路径', !!hit, JSON.stringify(rows))
  check('自定义路径 is_default=1', !!hit && hit.is_default === 1, JSON.stringify(hit))
}

// ================= T4: 阿里云百炼：编辑态切「按量 / Token Plan」 =================
// 百炼两条通道是两套域名 + 两套 key，切换必须真的把 Base URL 换掉并落库；
// 套餐下拉以前只在「新建供应商」时出现 ⇒ 已保存的供应商根本切不了通道。
const planSelect = (page) => page.locator('.sd-form-field:has(label:text-is("套餐类型")) select')
const baseUrlInput = (page) => page.locator('.sd-form-field:has(label:text-is("Base URL")) input')

async function testBailianPlanSwitch(ctx) {
  const { page, getCalls } = ctx
  console.log('\nT4 打开已保存的百炼供应商 ⇒ 套餐下拉回填 ⇒ 切 Token Plan 并落库')
  await page.locator('.sd-provider-item', { hasText: '阿里云百炼' }).click()
  await page.waitForSelector('.sd-form-field:has(label:text-is("端点路径")) select', { timeout: 5000 })
  const planOpts = await planSelect(page).locator('option').evaluateAll((els) => els.map((e) => e.value))
  check('编辑态就有套餐下拉（两条通道）', JSON.stringify(planOpts) === JSON.stringify(['api', 'token_plan']),
    JSON.stringify(planOpts))
  check('按 base_url 回填成当前通道（按量）', await planSelect(page).inputValue() === 'api',
    `got "${await planSelect(page).inputValue()}"`)

  await planSelect(page).selectOption('token_plan')
  const switched = await baseUrlInput(page).inputValue()
  check('切到 Token Plan ⇒ Base URL 换成 token-plan 域名',
    switched === 'https://token-plan.cn-beijing.maas.aliyuncs.com', switched)
  const epAfter = await endpointSelect(page).inputValue()
  check('切通道后端点仍是 chat/completions', epAfter === '/compatible-mode/v1/chat/completions', epAfter)

  await page.locator('.sd-btn-success', { hasText: '保存并添加' }).click()
  await page.waitForTimeout(300)
  const upd = cmds(await getCalls(), 'provider_update').map((c) => parseParams(c) || {})
  const last = upd[upd.length - 1] || {}
  check('provider_update 带上了新通道的 Base URL',
    (last.provider || {}).base_url === 'https://token-plan.cn-beijing.maas.aliyuncs.com',
    JSON.stringify(last.provider))
  const back = await planSelect(page).inputValue()
  check('保存后套餐下拉仍停在 Token Plan（反查回填闭环）', back === 'token_plan', `got "${back}"`)
}

// ================= T5: 页面零报错 =================
async function testNoJsErrors(ctx) {
  const { pageErrors } = ctx
  check('页面零 JS 报错', pageErrors.length === 0, pageErrors.slice(0, 3).join(' | '))
}

async function main() {
  const { server, browser, page, pageErrors, getCalls } = await openHarness()
  const ctx = { page, getCalls, pageErrors }

  await testSavedEndpointsListed(ctx)
  await testSelectPathPersists(ctx)
  await testCustomPathPersists(ctx)
  await testBailianPlanSwitch(ctx)
  await testNoJsErrors(ctx)

  await browser.close()
  await server.close()
  console.log(`\n=== ${pass} pass, ${fail} fail ===`)
  if (fail) { console.log('失败项：\n  ' + failures.join('\n  ')); process.exit(1) }
}

main().catch((e) => { console.error(e); process.exit(1) })
