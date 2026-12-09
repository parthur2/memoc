// tasksteps.test.mjs —— v1.15.0「LLM 自报步骤清单」前端解析 + 5 态映射契约测试
//
// 分层定位（与 appbar.test.mjs 同一套 check/pass/fail 口径）：
import fs from 'fs'
import path from 'path'
import { fileURLToPath, pathToFileURL } from 'url'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else { fail++; failures.push(name + (detail ? ' — ' + detail : '')); console.log('  FAIL  ' + name + (detail ? ' — ' + detail : '')) }
}

// 用户样例（属性值**不带引号**）—— 与后端 section_parse_test 的 SAMPLE 同一份原文
const SAMPLE = `<section tp=tasksteps>
	<step index=1 title=检查代码需求 description=具体实现方法 status=done></step>
	<step index=2 title=实现需求 description=具体实现方法 status=passed></step>
	<step index=3 title=验证需求是否完成 description=具体实现方法 status=running></step>
	<step index=4 title=任务总结 description=总结所有步骤的运行结果></step>
</section>`


  // ---- 1. 属性分词：无引号 + 值含空格（照后端「分词 + 边界判定」算法）----
async function testAttrs(ctx) {
  const { parseAttrs } = ctx.m
  const a1 = parseAttrs('tp=tasksteps')
  check('attrs/tp 单词', a1.length === 1 && a1[0][0] === 'tp' && a1[0][1] === 'tasksteps', JSON.stringify(a1))
  const a2 = parseAttrs('title=实现需求 description=具体实现方法')
  check('attrs/值含空格', a2.length === 2 && a2[1][1] === '具体实现方法', JSON.stringify(a2))
  const a3 = parseAttrs('index=3 title=验证需求是否完成 status=running')
  check('attrs/下一个属性为界', a3.length === 3 && a3[1][1] === '验证需求是否完成' && a3[2][1] === 'running', JSON.stringify(a3))
  const a4 = parseAttrs('title="带引号"')
  check('attrs/不剥引号（原样保留）', a4.length === 1 && a4[0][1] === '"带引号"', JSON.stringify(a4))
  const a5 = parseAttrs('bare index=2')
  check('attrs/裸 token 跳过', a5.length === 1 && a5[0][0] === 'index' && a5[0][1] === '2', JSON.stringify(a5))
}

  // ---- 2. 整块解析：用户样例必须原样可解析出 4 步 ----
async function testBlock(ctx) {
  const { parseSectionBlock } = ctx.m
  const b = parseSectionBlock(SAMPLE)
  check('block/样例可解析', !!b)
  check('block/tp', b && b.tp === 'tasksteps', b && b.tp)
  check('block/4 个 step', b && b.steps.length === 4, b && b.steps.length)
  const s0 = b && b.steps[0]
  check('block/step0 四属性', s0 && s0.index === 1 && s0.title === '检查代码需求'
        && s0.description === '具体实现方法' && s0.status === 'done', JSON.stringify(s0))
  check('block/raw 原样（供落库/注入）', b && b.raw === SAMPLE)
  check('block/无 tp 丢弃', parseSectionBlock('<section foo=1><step index=1></step></section>') === null)
  ctx.b = b
}

  // ---- 3. 状态归一：只认 5 个规范字面量，**不做别名映射**（用户拍板 B）----
async function testStatus(ctx) {
  const { STATUS_VALUES, normalizeStatus } = ctx.m
  const { b } = ctx
  check('status/5 规范值', STATUS_VALUES.length === 5
        && STATUS_VALUES.join(',') === 'pending,running,ignored,done,failed', STATUS_VALUES.join(','))
  check('status/规范外 passed → pending（不映射）', normalizeStatus('passed') === 'pending', normalizeStatus('passed'))
  // 样例里 status=passed（第 2 条）必须落到 pending、status 缺失（第 4 条）也必须 pending
  check('status/样例 step1(passed) → pending', b && b.steps[1].status === 'pending', b && b.steps[1].status)
  check('status/样例 step2(running) → running', b && b.steps[2].status === 'running', b && b.steps[2].status)
  check('status/样例 step3(缺失) → pending', b && b.steps[3].status === 'pending', b && b.steps[3].status)
}

  // ---- 4. 便捷封装：只取 tp=tasksteps ----
async function testParseTaskSteps(ctx) {
  const { parseTaskSteps } = ctx.m
  check('parseTaskSteps/取 4 步', parseTaskSteps(SAMPLE).length === 4)
  check('parseTaskSteps/其它 tp → []', parseTaskSteps('<section tp=other><step index=1></step></section>').length === 0)
  check('parseTaskSteps/空串 → []', parseTaskSteps('').length === 0)
}

  // ---- 4b. 正文里 section 块的切分 / 隐去（v1.15.1 需求 3）----
  // splitSections 与 parseSectionBlock 同一套起始边界（`<section` 后必须空白或 `>`），
  // 但只关心**位置**、不解析 tp —— 隐去时不能误伤正文里的普通文本。
async function testSections(ctx) {
  const { splitSections, stripSections } = ctx.m
  const mixed = '前文\n' + SAMPLE + '\n后文'
  const segs = splitSections(mixed)
  check('splitSections/两段正文 + 一块 section',
    segs.length === 3 && segs[0].kind === 'text' && segs[1].kind === 'section' && segs[2].kind === 'text',
    JSON.stringify(segs.map((s) => s.kind)))
  check('splitSections/section 段是原文切片', segs[1].text === SAMPLE)
  check('splitSections/无块时单 text 段',
    splitSections('就是一段普通文字').length === 1 && splitSections('就是一段普通文字')[0].text === '就是一段普通文字')
  check('splitSections/挡 <sectionx> 前缀',
    splitSections('<sectionx tp=a></sectionx>').length === 1)
  // 未闭合块（流式中 / 被截断）→ 吞到文末（协议原文不许在气泡里闪现）
  const openOnly = splitSections('说明文字\n<section tp=tasksteps>\n<step index=1')
  check('splitSections/未闭合块吞到文末',
    openOnly.length === 2 && openOnly[0].text === '说明文字\n' && openOnly[1].kind === 'section'
      && openOnly[1].text.endsWith('<step index=1'), JSON.stringify(openOnly.map((s) => s.kind)))
  check('stripSections/只留正文', stripSections(mixed) === '前文\n\n后文', JSON.stringify(stripSections(mixed)))
  check('stripSections/多块全去',
    stripSections(SAMPLE + '中' + SAMPLE) === '中', JSON.stringify(stripSections(SAMPLE + '中' + SAMPLE)))
  check('stripSections/无块透传', stripSections('abc') === 'abc')
  check('stripSections/空串', stripSections('') === '' && stripSections(undefined) === '')
}

  // ---- 4c. 真实 LLM 样本：CJK 粘连的 `status=`（v1.15.2 B2 容错口径，用户拍板）----
async function testB2Tolerance(ctx) {
  const { parseTaskSteps, parseSectionBlock } = ctx.m
  // 真机上抓到过：`description=…（测试编号 021244）status=done` —— 汉字括号与 `status` 之间
  // **没有空白**。v1.15.2 前严格口径会把 `）status` 整个当 key ⇒ 读不到 status ⇒ 该步显示"待执行"。
  // B2 = key 起点必须是 ASCII 标识符起头 + 前一个字符是「空白或非 ASCII」⇒ 粘连可读。
  const REAL = '<section tp=tasksteps><step index=4 title=任务总结 '
    + 'description=成功计算出 1 到 5 的和为 15，任务完成（测试编号 021244）status=done></step></section>'
  const real = parseTaskSteps(REAL)
  check('B2/粘连 status 可读 → done',
    real.length === 1 && real[0].status === 'done', JSON.stringify(real))
  check('B2/粘连处 description 保留全角右括号',
    real[0].description === '成功计算出 1 到 5 的和为 15，任务完成（测试编号 021244）',
    JSON.stringify(real[0].description))
  check('B2/title 不受影响', real[0].title === '任务总结')

  // B2 边界：**不能**把 ASCII 表达式里的 `k=` 也当边界（否则 description 会被乱截）
  check('B2/半角标点粘连不算边界（for($i=1 留在值里）', (() => {
    const a = parseTaskSteps('<section tp=tasksteps><step index=1 title=T '
      + 'description=loop for($i=1;i<n;i++) status=done></step></section>')
    return a.length === 1 && a[0].description === 'loop for($i=1;i<n;i++)' && a[0].status === 'done'
  })(), 'ASCII 表达式被误判成属性边界')
  // B2 已知代价（用户已知悉并接受）：空白之后的 ASCII `k=` 仍算边界 ⇒ 值截断 + 多出伪属性
  check('B2/已知代价：空白后的 ASCII k= 仍算边界（值截断到 set）', (() => {
    const a = parseTaskSteps('<section tp=tasksteps><step index=1 title=T '
      + 'description=set a=b status=done></step></section>')
    return a.length === 1 && a[0].description === 'set' && a[0].status === 'done'
  })())
  // tp 自身不受影响（它是块标签的第一个属性，无空白前缀）
  check('B2/tp 解析不受影响',
    parseSectionBlock('<section tp=tasksteps><step index=1 title=A></step></section>').tp === 'tasksteps')
}

  // ---- 5. StepFeed.jsx 5 态 → icon/cls 静态契约（防 5 态之一被删/改名/漏 icon）----
async function testStepFeedContract(ctx) {
  // v1.15.1：步骤卡从会话区（col/Conv.jsx）搬到辅助区（aside/StepFeed.jsx）—— 真源随之搬家，
  // 契约断言改读新文件（漏改会让这条测试"测到空气"，见项目教训）。
  const feed = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/aside/StepFeed.jsx'), 'utf8')
  const expect = { pending: 'todo', running: 'run', ignored: 'ignored', done: 'done', failed: 'fail' }
  for (const [st, cls] of Object.entries(expect)) {
    const re = new RegExp(`${st}:\\s*\\{\\s*cls:\\s*'${cls}'[^}]*icon:\\s*'([a-z]+)'`)
    const mt = feed.match(re)
    check(`StepFeed/状态 ${st} → cls=${cls} + icon`, !!mt, mt ? mt[1] : '未匹配')
  }
  // 图标必须真在 icons.jsx 的 PATHS 里注册（否则渲染成空方框）
  const icons = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/shared/icons.jsx'), 'utf8')
  for (const name of ['circle', 'ignore', 'spin', 'ok', 'err', 'steps']) {
    check(`icons/已注册 ${name}`, new RegExp(`\\b${name}\\s*:`).test(icons))
  }
  // 挂载点契约：AuxPane 必须有「任务步骤」页签 + 渲染 StepFeed；Conv 必须不再渲染步骤卡
  // 🔴 v1.32.0：辅助区工具栏抽成了子组件 AuxBar.jsx ⇒ 页签在 AuxBar 里，AuxPane 只做装配。
  const auxPane = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/aside/AuxPane.jsx'), 'utf8')
  const auxBar = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/aside/AuxBar.jsx'), 'utf8')
  // 🔴 v1.45.0：AuxBar 的函数超长拆分把页签抽成了 <AuxTab> 子组件 ⇒ 页签 id 由 `tab={t}` 承载
  //    （运行时 React 仍渲染出 data-aux="steps"，产品行为零变化）。
  // 🔴 2026-11-01：页签**清单与文案**已从 AuxBar 的硬编码搬进 lib/auxTools.js（数据驱动），
  //    AuxBar 只按清单渲染 ⇒ 断言跟着真源走（清单一变，这里就红）。
  const auxTools = await import('../src/lib/auxTools.js')
  check('AuxPane/有 steps 页签', /<AuxTab/.test(auxBar)
    && auxTools.AUX_TOOLS.includes('steps')
    && /任务步骤/.test(auxTools.AUX_TAB_META.steps.label)
    && /<AuxBar/.test(auxPane))
  check('AuxPane/steps 分支渲染 StepFeed', /tool === 'steps'[\s\S]{0,120}<StepFeed/.test(auxPane))
  const conv = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/col/Conv.jsx'), 'utf8')
  check('Conv/已无步骤卡', !/StepCard|parseTaskSteps/.test(conv))
  // 🔴 对话正文的渲染已搬到 components/shared/ConvTimeline.jsx（col/Conv.jsx 只剩壳）
  //    ⇒ 「正文先 stripSections」这条契约跟着真源走，行为不变。
  const timeline = fs.readFileSync(path.join(webuiRoot, 'src/components/shared/ConvTimeline.jsx'), 'utf8')
  check('ConvTimeline/正文先 stripSections', /splitToolCalls\(stripSections\(/.test(timeline))
  ctx.feed = feed
  ctx.auxPane = auxPane
}

  // ---- 6. 面板唯一数据源 = messagelist.tasksteps（2026-10-21 加）----
async function testDataSource(ctx) {
  const { feed, auxPane } = ctx
  //
  // 用户报障：面板显示的是**工具流水**（一行一个 web_search），不是 LLM 自报的步骤清单。
  // 根因在数据源没到位（前端两条打开路径只有慢路径取 tasksteps）⇒ 面板只好回落到
  // 渲染 tool / plan 事件。回落分支已删除，这里锁死它**不被加回来**。
  // 注意用词边界：行组件叫 TaskStepRow（**包含** "StepRow" 子串），
  // 不加 \b 会把正常代码判成"回落还在"（本轮第一版就踩了这个 ⇒ 断言自身假红）。
  check('StepFeed/不再有 tool 事件回落（无 StepRow）', !/\bStepRow\b/.test(feed))
  check('StepFeed/不再有 plan 事件回落（无 PendingRow/planTotal）',
    !/PendingRow|planTotal/.test(feed))
  check('StepFeed/唯一渲染入口 = parseTaskSteps(tasksteps)', /parseTaskSteps\(tasksteps\)/.test(feed))
  check('AuxPane/不再把 steps/plan/planTotal/busy 传给 StepFeed',
    !/<StepFeed[\s\S]{0,200}\b(steps|plan|planTotal|busy)=/.test(auxPane))
}

  // ---- 7. 打开会话的两条路径都要取 tasksteps（2026-10-21 加）----
async function testOpenPaths(ctx) {
  //
  // 应用启动时 list_sessions 已把会话塞进内存 ⇒ 点左栏**必走快路径**；
  // 快路径不取 tasksteps ⇒ 面板永远拿不到 ⇒ 又退回工具流水。
  // 🔴 静态契约只能查「有没有调这个命令」，查不出「参数有没有传对」——
  //    真正的保障是 L3 动态闸门 test/scripts/verify_tasksteps_panel.py（已做对照实验）。
  // 🔴 回灌取数已从 useAppActions.js 拆到 app/sessionRows.js（30KB 红线）⇒ 断言跟着真源走。
  const rows = fs.readFileSync(path.join(webuiRoot, 'src/app/sessionRows.js'), 'utf8')
  check('回灌里调 loadSessionTaskSteps', /loadSessionTaskSteps\(/.test(rows))
  const actions = fs.readFileSync(path.join(webuiRoot, 'src/app/useAppActions.js'), 'utf8')
  check('useAppActions/快路径不单独传 tasksteps（两条路径统一走 restoreToolLogs）',
    /restoreToolLogs\(session, cid\)/.test(actions)
    && !/restoreToolLogs\(session, cid,\s*hist/.test(actions))
  const bridge = fs.readFileSync(path.join(webuiRoot, 'src/lib/projects/commandsSession.js'), 'utf8')
  check('前端/loadSessionTaskSteps 走后端同名命令', /'load_session_tasksteps'/.test(bridge))
  const cpp = fs.readFileSync(
    path.join(webuiRoot, '..', 'src', 'midware', 'project', 'project_bridge.cpp'), 'utf8')
  check('后端/load_session_tasksteps 已注册进命令表',
    /"load_session_tasksteps"/.test(cpp) && /cmdLoadSessionTaskSteps/.test(cpp))
}

async function main() {
  // Windows 绝对路径必须先转 file:// URL，否则默认 ESM loader 报 ERR_UNSUPPORTED_ESM_URL_SCHEME
  const m = await import(pathToFileURL(path.join(webuiRoot, 'src/lib/sectionParse.js')).href)
  const ctx = { m }

  await testAttrs(ctx)
  await testBlock(ctx)
  await testStatus(ctx)
  await testParseTaskSteps(ctx)
  await testSections(ctx)
  await testB2Tolerance(ctx)
  await testStepFeedContract(ctx)
  await testDataSource(ctx)
  await testOpenPaths(ctx)

  console.log(`\n== tasksteps.test: PASS ${pass} / FAIL ${fail} ==`)
  if (fail) { console.log('失败项:'); failures.forEach(f => console.log('  - ' + f)) }
  process.exit(fail ? 1 : 0)
}

main().catch((e) => { console.error('跑挂了:', e); process.exit(2) })

//   · 后端解析核心（src/agent/llm/section_parse.cpp）→ _test/section_parse（C++ 单元，28 条）
//   · 前端解析同口径（src/lib/sectionParse.js）→ **本文件**（纯 Node，不起浏览器）
//     —— 前端另一份实现，必须与后端逐条对齐；一旦漂移，DB 里对的步骤在界面上会解析不出来。
//   · 真实 UI 落库/显示/注入 → _test/verify_tasksteps_ui.py（需真 LLM，-Live 才跑）
// 本文件不依赖 CEF / 不起 memoc.exe；只用 Node 直接 import 前端模块（Node 22 语法探测可加载 ESM .js）。
// 用法：在 webui/ 下 `node e2e/tasksteps.test.mjs`
