// selftest-settings.mjs —— 设置对话框 / providerApi 的纯函数自检
//
// 覆盖（C 路验收清单）：

globalThis.window = { addEventListener() {}, removeEventListener() {} }
// 🔴 bridge.js 在模块顶层就写 `window.onCppEvent = ...`，Node 里没有 window
//    ⇒ 必须在 import bridge 之前先塞一个最小 window 桩。

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const { normalizeSettingsTab, isKnownSettingsTab, SETTINGS_MENU, SETTINGS_DEFAULT_TAB } =
  await import('./src/components/settings/menu.js')
const { foldParams, foldKey, providerApi, providersOf, modelsOf, isOk,
  chatModelsOf, defaultChatModel, toModelOption } =
  await import('./src/lib/providerApi.js')
const { chatStartExtra } = await import('./src/lib/bridge.js')
const { CL_CMD_READ, CL_CMD_WRITE, CL_CMD_RESTORE, CL_CMD_TEST, CL_CMD_TEST_RESULT,
  readCompressConfig, writeCompressConfig, restoreCompressConfig, startCompressTest } =
  await import('./src/lib/compresslab.js')
const { PROVIDER_TEMPLATES, findTemplatePlan } =
  await import('./src/components/settings/model/constants.js')
const { keyHostHint } = await import('./src/components/settings/model/keyHostHint.js')

let passed = 0
let failed = 0

function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) {
    passed++
    console.log(`PASS  ${name}  ⇒ ${a}`)
  } else {
    failed++
    console.log(`FAIL  ${name}  ⇒ 实际 ${a} / 期望 ${e}`)
  }
}

function checkTrue(name, actual) { check(name, !!actual, true) }
function checkFalse(name, actual) { check(name, !!actual, false) }

console.log('=== 1~3 normalizeSettingsTab ===')
check("normalizeSettingsTab('models')", normalizeSettingsTab('models'), 'models')
check("normalizeSettingsTab('general')", normalizeSettingsTab('general'), 'general')
check("normalizeSettingsTab('about')", normalizeSettingsTab('about'), 'about')
check("normalizeSettingsTab('nope')", normalizeSettingsTab('nope'), SETTINGS_DEFAULT_TAB)
check("normalizeSettingsTab('')", normalizeSettingsTab(''), SETTINGS_DEFAULT_TAB)
check('normalizeSettingsTab(undefined)', normalizeSettingsTab(undefined), SETTINGS_DEFAULT_TAB)

console.log('=== 4 isKnownSettingsTab ===')
for (const item of SETTINGS_MENU) checkTrue(`isKnownSettingsTab('${item.id}')`, isKnownSettingsTab(item.id))
checkFalse("isKnownSettingsTab('nope')", isKnownSettingsTab('nope'))
checkFalse('isKnownSettingsTab(undefined)', isKnownSettingsTab(undefined))

console.log('=== 5 providerApi 入参折叠 camelCase → snake_case ===')
check("foldKey('providerId')", foldKey('providerId'), 'provider_id')
check("foldKey('apiKey')", foldKey('apiKey'), 'api_key')
check("foldKey('ids')", foldKey('ids'), 'ids')
check("foldKey('id')", foldKey('id'), 'id')
check("foldKey('endpoint')", foldKey('endpoint'), 'endpoint')
check("foldParams({ providerId: 7, apiKey: 'k' })", foldParams({ providerId: 7, apiKey: 'k' }),
  { provider_id: 7, api_key: 'k' })
check("foldParams({ ids: [1, 2], sortOrder: 3 })", foldParams({ ids: [1, 2], sortOrder: 3 }),
  { ids: [1, 2], sort_order: 3 })
check('foldParams(undefined)', foldParams(undefined), {})

console.log('=== 6 无桥（dev mock）不抛异常 ===')
checkTrue('无 window.cppBridge', typeof window.cppBridge !== 'function')
const listRes = await providerApi.list()
checkTrue('providerApi.list() 回包 ok', isOk(listRes))
checkTrue('providerApi.list() 取到供应商数组', providersOf(listRes).length > 0)
const modelRes = await providerApi.listModels(1)
checkTrue('providerApi.listModels(1) 取到模型数组', modelsOf(modelRes).length > 0)
const saveRes = await providerApi.saveModel({ providerId: 1, modelId: 'x-1' })
checkTrue('providerApi.saveModel() 回包 ok', isOk(saveRes))
// 🔴 预览里没有真实网络通道 ⇒ 拉取模型如实回 ok:false（不编假列表冒充供应商返回）
const fetchRes = await providerApi.fetchModels('https://example.invalid/v1/chat', 'sk-x')
check('providerApi.fetchModels() 如实回 ok:false', fetchRes.ok, false)
check("providerApi.fetchModels() reason", fetchRes.reason, 'fetch_failed')
const delRes = await providerApi.removeModel(999)
check('providerApi.removeModel(999) 不抛且回包', delRes.ok, true)

console.log('=== 7 对话页模型下拉的进项口径（chatModelsOf / defaultChatModel / toModelOption）===')
// 模型全列表口径：不按 category 过滤（字段已删）—— 只排停用行（status===0），
// 与 C++ 侧 provider_store::resolveChatModel 同口径。
const MM_ROWS = [
  { model_id: 'a', display_name: 'A', model_type: 'text', status: 1, is_default: 0 },
  { model_id: 'b', display_name: '', model_type: 'reasoning', status: 1, is_default: 1 },
  { model_id: 'c', display_name: 'C', model_type: 'multimodal', status: 1, is_default: 1 },
  { model_id: 'd', display_name: 'D', model_type: 'text', status: 0, is_default: 0 },
]
check('chatModelsOf 全列表只排停用', chatModelsOf({ models: MM_ROWS }).map((m) => m.model_id), ['a', 'b', 'c'])
check('defaultChatModel 取 is_default=1 的第一条', defaultChatModel(chatModelsOf({ models: MM_ROWS })).model_id, 'b')
check('defaultChatModel 无默认时取第一条', defaultChatModel(chatModelsOf({ models: [MM_ROWS[0]] })).model_id, 'a')
check('defaultChatModel 空列表 ⇒ null（不下发 model_id）', defaultChatModel([]), null)
// 🔴 下拉选项的 id = **模型行主键 mid**（整数），不是模型名字符串（见 AGENTS.md 七·模型标识强规则）。
check('toModelOption 空 display_name 回落 model_id', toModelOption({ mid: 7, model_id: 'x', display_name: '' }), { id: 7, label: 'x' })
check('toModelOption 有别名用别名', toModelOption({ mid: 8, model_id: 'qwen27B', display_name: 'local-qwen' }), { id: 8, label: 'local-qwen' })

console.log('=== 8 chat_start 第 3 参载荷（chatStartExtra）===')
// 🔴 「没选」必须整条缺席，不能编码成 {"model_ref":""} —— 那与「显式回到默认」不可区分。
// 🔴 模型键名是 **model_ref**（= models.mid，模型行主键整数）—— 不是 model_id 字符串
//    （见 lib/bridge_chat.js 的 M_F_MODEL_REF 与 src/uipc/model_cmd.h 的 kMFModelRef）。
check('未传 opts', chatStartExtra(), '')
check('opts.modelId === undefined（没选）', chatStartExtra({ modelId: undefined }), '')
check("opts.modelId === ''（显式回到默认）", chatStartExtra({ modelId: '' }), '{"model_ref":""}')
check('opts.modelId === "MiniMax-M3"', chatStartExtra({ modelId: 'MiniMax-M3' }), '{"model_ref":"MiniMax-M3"}')

// 桌面端 vision：images 数组（含空数组）才带字段 —— C++ handleChatStart 覆盖语义，
// 空数组 = 显式清空上一轮的图；undefined = 不带字段（C++ 保持原 pending_images）。
console.log('=== 8b chat_start 第 3 参 vision 图片（chatStartExtra.images）===')
check('images === undefined（老调用方，不带字段）', chatStartExtra({ modelId: 'M' }), '{"model_ref":"M"}')
check('images 空数组（显式清空）', chatStartExtra({ images: [] }), '{"images":[]}')
check("images + modelId 组合", chatStartExtra({ modelId: '', images: ['D:/img/a.png'] }),
  '{"model_ref":"","images":["D:/img/a.png"]}')
check('images 多张保持数组顺序', chatStartExtra({ images: ['D:/a.png', 'D:/b.jpg'] }),
  '{"images":["D:/a.png","D:/b.jpg"]}')
check('images 非数组（脏数据）不带字段', chatStartExtra({ images: 'D:/a.png' }), '')

// 会话级用户消息队列：本轮要消费的队列行 id + 并入上下文的插入文本。
// queue_ids：数组才带（空数组 = 显式「本轮不消费队列」）；insert_msg：非空字符串才带。
// 两个键都没传时 ⇒ 载荷与从前逐字相同（老调用方不受影响）。
console.log('=== 8c chat_start 第 3 参队列消费（chatStartExtra.queueIds / insertMsg）===')
check('queueIds 未传（老调用方，不带字段）', chatStartExtra({ modelId: 'M' }), '{"model_ref":"M"}')
check('queueIds 单个', chatStartExtra({ queueIds: [7] }), '{"queue_ids":[7]}')
check('queueIds 多个保持顺序', chatStartExtra({ queueIds: [3, 5, 9] }), '{"queue_ids":[3,5,9]}')
check('queueIds 空数组（显式本轮不消费队列）', chatStartExtra({ queueIds: [] }), '{"queue_ids":[]}')
check('queueIds 非数组（脏数据）不带字段', chatStartExtra({ queueIds: 7 }), '')
check('insertMsg 空串（不带字段）', chatStartExtra({ insertMsg: '' }), '')
check('insertMsg undefined（不带字段）', chatStartExtra({ insertMsg: undefined }), '')
check('insertMsg 非空', chatStartExtra({ insertMsg: '补充一句' }), '{"insert_msg":"补充一句"}')
check('modelRef + queueIds + insertMsg 同在', chatStartExtra({ modelId: 5, queueIds: [2], insertMsg: 'x' }),
  '{"model_ref":5,"queue_ids":[2],"insert_msg":"x"}')
check('queueIds + insertMsg（无模型）', chatStartExtra({ queueIds: [1], insertMsg: 'y' }),
  '{"queue_ids":[1],"insert_msg":"y"}')

console.log('=== 9 「上下文」页签（compress.yaml 编辑 + 压缩测试台）===')
// 9.1 页签契约：id 必须在 menu.js 的唯一词表里（否则点菜单进不去 / 外部跳转落白屏）。
check("normalizeSettingsTab('context')", normalizeSettingsTab('context'), 'context')
checkTrue("isKnownSettingsTab('context')", isKnownSettingsTab('context'))
const ctxItem = SETTINGS_MENU.find((m) => m.id === 'context')
checkTrue('SETTINGS_MENU 里有 context 项', !!ctxItem)
check('context 页签标题', ctxItem && ctxItem.label, '上下文')
check('设置页共 5 个页签', SETTINGS_MENU.map((m) => m.id), ['general', 'models', 'skills', 'context', 'about'])

// 9.2 桥命令名：与后端 src/midware/project/project_bridge_compress.cpp 逐字一致（拼错 = 点按钮没反应）。
check('压缩配置读命令名', CL_CMD_READ, 'read_compress_config')
check('压缩配置写命令名', CL_CMD_WRITE, 'write_compress_config')
check('压缩配置恢复默认命令名', CL_CMD_RESTORE, 'restore_compress_config')
check('压缩测试起任务命令名', CL_CMD_TEST, 'run_compress_test')
check('压缩测试取结果命令名', CL_CMD_TEST_RESULT, 'run_compress_test_result')

// 9.3 无桥（dev 预览）时四个入口都必须**抛错**并给出可读原因 —— 绝不静默「没反应」。
async function expectReject(fn, name) {
  let err = null
  try { await fn() } catch (e) { err = e }
  checkTrue(`${name} 无桥时抛错（不静默）`, !!err)
  checkTrue(`${name} 错误文案提到 cppBridge`, !!err && String(err.message).includes('cppBridge'))
}
await expectReject(() => readCompressConfig(), 'readCompressConfig')
await expectReject(() => writeCompressConfig('s', 'p'), 'writeCompressConfig')
await expectReject(() => restoreCompressConfig(), 'restoreCompressConfig')
await expectReject(() => startCompressTest('ctx', 'demand'), 'startCompressTest')

// ============================================================================
// 10 压缩测试台：模型选择 + 「摘要为空」必须显示原因（2026-10-26 报障那条链）
// ============================================================================
// 🔴 这一段是**源码契约**（读源码逐字比对）：页面是 JSX（这个自检不带 --jsx=automatic，
//    打包不了）⇒ 只能读源码断言「关键行还在」—— 防止以后有人把模型选择器/错误显示删掉。
console.log('=== 10 压缩测试台：模型选择 ===')

// webui 根（脚本可能从仓库根跑）。
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'settings', 'ContextSettings.jsx'))) return c
  }
  return path.resolve(here, '..')
}
function repoRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'midware', 'project', 'project_bridge_compress.cpp'))) return c
  }
  return path.resolve(here, '..')
}
const readSrc = (rel) => fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
const readRepo = (rel) => fs.readFileSync(path.join(repoRoot(), rel), 'utf8')

const labHookSrc = readSrc('src/components/settings/useCompressLab.js')
const labViewSrc = readSrc('src/components/settings/ContextSettings.jsx')
const clSrc = readSrc('src/lib/compresslab.js')

// 10.1 模型列表口径：来自模型库（与对话页同源），下拉 value 是 **mid**（不是模型名）。
checkTrue('useCompressLab 用 providerApi.listAllModels 取模型列表',
  labHookSrc.includes('providerApi.listAllModels()'))
checkTrue('useCompressLab 用 chatModelsOf 过滤（与对话页同口径）',
  labHookSrc.includes('chatModelsOf('))
checkTrue('useCompressLab 默认值走 defaultChatModel（全局默认模型）',
  labHookSrc.includes('defaultChatModel('))
checkTrue('useCompressLab 传给后端的是 modelId（mid 整数）',
  /runCompressTest\(context,\s*demand,\s*modelId\)/.test(labHookSrc))

// 10.2 前端桥：起任务必须带上 mid（≤0 = 后端回落全局默认模型）。
checkTrue('compresslab 的 run_compress_test 载荷带 mid',
  /CL_CMD_TEST,\s*\{\s*context,\s*demand,\s*mid:/.test(clSrc))
checkTrue('compresslab 的 runCompressTest 签名是 (context, demand, mid, opts)',
  /export async function runCompressTest\(context, demand, mid = 0, opts = \{\}\)/.test(clSrc))

// 10.3 页面：模型下拉存在，且选中态是 mid。
checkTrue('ContextSettings 有模型下拉（data-testid=ctx-lab-model）',
  labViewSrc.includes("data-testid=\"ctx-lab-model\""))
checkTrue('模型下拉的选中值是 lab.modelId（mid）',
  /value=\{lab\.modelId \|\| ''\}/.test(labViewSrc))
checkTrue('模型下拉的选项 key 是 m.mid', labViewSrc.includes('key={m.mid}'))

// 10.4 🔴 「摘要为空」必须显示原因（不许静默）：后端回包里的 err 要显示成错误条。
checkTrue('useCompressLab 把回包里的 err 显示出来（软诊断不静默）',
  /if \(res && res\.err\) setErr\(/.test(labHookSrc))
checkTrue('ContextSettings 显示错误条（role=alert）',
  labViewSrc.includes('className="z-set-err" role="alert"'))
checkTrue('ContextSettings 有「没拿到摘要」的提示（ctx-lab-empty）',
  labViewSrc.includes("data-testid=\"ctx-lab-empty\""))
checkTrue('结果区显示结束原因 finish_reason',
  labViewSrc.includes('result.finish_reason'))
checkTrue('🔴 waitCompressTest 不因软诊断抛错（err 走结果，不走异常）',
  /if \(res && res\.done\) return res/.test(clSrc) && !/res\.err[^)]*\)\s*throw/.test(clSrc))

console.log('=== 10b 压缩测试台：后端契约（源码层）===')
const bridgeSrc = readRepo('src/midware/project/project_bridge_compress.cpp')
const taskSrc = readRepo('src/agent/internal/internal_task.cpp')
const llmSrc = readRepo('src/agent/infra/llm/llm_manager.cpp')
const labCppSrc = readRepo('src/agent/internal/compress/compress_lab.cpp')

// 10.5 后端按 mid 解析模型（mid 才是模型标识；名字可跨供应商重名）。
checkTrue('桥命令读 mid 入参', bridgeSrc.includes('getLL(a, "mid", 0)'))
checkTrue('桥命令按 mid 解析模型（resolveChatModelByMid）',
  bridgeSrc.includes('resolveChatModelByMid('))
checkTrue('mid ≤ 0 回落全局默认模型', /if \(mid <= 0\)/.test(bridgeSrc))

// 10.6 🔴 「只有思考、没有正文」必须能查出原因。
checkTrue('internal_task 采集 finish_reason（Done chunk）',
  taskSrc.includes('c.finish_reason'))
checkTrue('internal_task 有「正文为空」的诊断函数',
  taskSrc.includes('describeEmptyBody'))
checkTrue('诊断文案点明「输出被截断」',
  taskSrc.includes('输出被截断'))
checkTrue('🔴 内部调用不再下发 max_tokens（输出上限机制已删）',
  !taskSrc.includes('req.max_tokens') && !taskSrc.includes('llm.max_output') &&
  !/max_output_tokens\s*=/.test(taskSrc))
checkTrue('llm_manager 把 finish_reason 补成 Done chunk（以前整个丢失）',
  llmSrc.includes('appendFinishReasonChunk') &&
  llmSrc.includes('done.finish_reason = finish_reason'))
checkTrue('compress_lab 把诊断写进 err（不静默）',
  labCppSrc.includes('ir.empty_reason'))

// 10.7 🔴 2026-10-26 口径：数值策略搬到 base_config；长度要求写死在 system 段。
const yamlSrc = readRepo('src/.memoc/agent/compress.yaml')
const runSrc = readRepo('src/agent/internal/compress/compress_run.cpp')
checkTrue('compress.yaml 里没有 max_output_tokens（上限机制已删）',
  !/^max_output_tokens:/m.test(yamlSrc))
checkTrue('compress.yaml 里没有 max_chars（长度写死在 prompt）',
  !/^max_chars:/m.test(yamlSrc))
checkTrue('compress.yaml 里没有 threshold_ratio（已移到 base_config）',
  !/^threshold_ratio:/m.test(yamlSrc))
checkTrue('compress.yaml 里没有 enabled（已移到 base_config）',
  !/^enabled:/m.test(yamlSrc))
checkTrue('compress.yaml 的 system 段写死 30%-50%',
  yamlSrc.includes('30%-50%'))
checkTrue('压缩的开关与触发比例从 base_config 读',
  runSrc.includes('CfgTable::Base') && runSrc.includes('"compress"'))

console.log('=== 11 「技能」页签（Skill 宿主）===')
// 11.1 页签契约：id 必须在 menu.js 的唯一词表里（否则点菜单进不去 / 外部跳转落白屏）。
check("normalizeSettingsTab('skills')", normalizeSettingsTab('skills'), 'skills')
checkTrue("isKnownSettingsTab('skills')", isKnownSettingsTab('skills'))
const skItem = SETTINGS_MENU.find((m) => m.id === 'skills')
checkTrue('SETTINGS_MENU 里有 skills 项', !!skItem)
check('skills 页签标题', skItem && skItem.label, '技能')

// 11.2 桥命令名：与后端 src/midware/project/project_bridge_skill.cpp 逐字一致（拼错 = 点按钮没反应）。
const skillBridgeSrc = readRepo('src/midware/project/project_bridge_skill.cpp')
const skillDispatchSrc = readRepo('src/midware/project/project_bridge.cpp')
const skillLibSrc = readSrc('src/lib/skill.js')
const skillViewSrc = readSrc('src/components/settings/SkillSettings.jsx')
for (const cmd of ['skill_list', 'skill_remove', 'skill_search', 'skill_install']) {
  checkTrue(`后端派发 ${cmd}`, skillDispatchSrc.includes(`"${cmd}"`))
  checkTrue(`前端调用 ${cmd}`, skillLibSrc.includes(`'${cmd}'`))
}
checkTrue('后端实现有 skillList / skillRemove / skillSearch / skillInstall 四个处理函数',
  skillBridgeSrc.includes('cmdSkillList') && skillBridgeSrc.includes('cmdSkillRemove') &&
  skillBridgeSrc.includes('cmdSkillSearch') && skillBridgeSrc.includes('cmdSkillInstall'))
checkTrue('技能页有「已安装」分组', skillViewSrc.includes('已安装'))
checkTrue('技能页有「商店」分组', skillViewSrc.includes('商店'))
checkTrue('skillhub 没装时给官方文档地址', skillViewSrc.includes('skillhub.cn/install/skillhub.md'))

// 11.3 商店结果必须结构化：官方 CLI 自带 search --json，不能把文本原样塞进界面。
const skillCliSrc = readRepo('src/midware/skill/skill_cli.cpp')
const skillSearchSrc = readRepo('src/agent/infra/skill/skill_search.h')
checkTrue('后端商店搜索走官方 CLI 的 --json', skillCliSrc.includes('"--json"'))
checkTrue('后端有商店结果结构（StoreHit）', skillSearchSrc.includes('StoreHit'))
checkTrue('前端商店结果渲染成卡片', skillViewSrc.includes('sk-card'))
checkTrue('卡片可一键安装（不用手抄 slug）', skillViewSrc.includes('sk-install-hit'))
checkTrue('前端用后端的结构化 results', skillViewSrc.includes('res.results'))

// 11.4 技能页结构：顶部 2 个页签 + 商店保留搜索 + 结果一行 3 张卡片 + 图标 + 分类 + 详情。
const skillScss = readSrc('src/styles/zone/skill.scss')
const skillStoreSrc = readRepo('src/agent/infra/skill/skill_store.h')
checkTrue('顶部有两个页签容器', skillViewSrc.includes('sk-tabs') && skillViewSrc.includes('sk-tab'))
checkTrue('页签含「商店」与「已安装」两项', skillViewSrc.includes('商店') && skillViewSrc.includes('已安装'))
checkTrue('商店保留搜索框', skillViewSrc.includes('sk-search-input'))
checkTrue('搜索结果用网格排布', skillScss.includes('.sk-grid'))
checkTrue('网格一行 3 张卡片', skillScss.includes('repeat(3, minmax(0, 1fr))'))
// 🔴 降列断点一旦高于设置对话框的实际宽度，3 列就被悄悄降成 2 列（真机量到视口 900px / 面板 609px）。
const twoColMq = skillScss.match(/@media \(max-width: (\d+)px\)[^}]*repeat\(2/)
checkTrue('降列断点不高于 560px（面板 ~610px 时必须仍是 3 列）', !!twoColMq && Number(twoColMq[1]) <= 560)
checkTrue('卡片有图标位（emoji 优先 / 首字母徽章兜底）',
  skillViewSrc.includes('sk-ico-emoji') && skillViewSrc.includes('sk-ico-letter'))
checkTrue('卡片有分类（命名空间 + 来源）', skillViewSrc.includes('sk-cat-ns') && skillViewSrc.includes('sk-cat-src'))
checkTrue('卡片可展开看详情', skillViewSrc.includes('sk-detail') && skillViewSrc.includes('onOpen'))
checkTrue('详情展开时卡片跨整行', skillScss.includes('.sk-card-on'))
checkTrue('后端已装技能带 emoji（icon 真源）', skillStoreSrc.includes('emoji'))
checkTrue('后端商店结果带分类字段 ns', skillSearchSrc.includes('ns'))
checkTrue('后端桥命令回传 emoji', skillBridgeSrc.includes('"emoji"'))
checkTrue('后端桥命令回传 ns', skillBridgeSrc.includes('"ns"'))

console.log('=== 11 供应商模板：阿里云百炼（按量计费 / Token Plan 两条通道）===')
const bailian = PROVIDER_TEMPLATES.find((t) => t.name === 'bailian')
checkTrue('模板里登记了阿里云百炼', !!bailian)
check('显示名是「阿里云百炼」', bailian?.display_name, '阿里云百炼')
check('两条通道 = 按量计费 + Token Plan', (bailian?.plans || []).map((p) => p.plan_type), ['api', 'token_plan'])
check('按量 Base URL 与官方文档逐字一致', bailian?.plans[0]?.base_url, 'https://dashscope.aliyuncs.com')
check('Token Plan Base URL 与官方文档逐字一致',
  bailian?.plans[1]?.base_url, 'https://token-plan.cn-beijing.maas.aliyuncs.com')
check('两条通道的默认端点都是 chat/completions（运行时只实现 openai chat）',
  (bailian?.plans || []).map((p) => p.endpoints.find((e) => e.is_default === 1)?.path),
  ['/compatible-mode/v1/chat/completions', '/compatible-mode/v1/chat/completions'])
check('按量通道带 embeddings 候选端点',
  (bailian?.plans[0]?.endpoints || []).some((e) => e.path === '/compatible-mode/v1/embeddings'), true)

console.log('=== 12 套餐反查：编辑已保存的供应商时回填套餐下拉（据此切通道）===')
check('base_url 命中按量通道', findTemplatePlan('https://dashscope.aliyuncs.com')?.plan.plan_type, 'api')
check('尾斜杠不算差异', findTemplatePlan('https://dashscope.aliyuncs.com/')?.plan.plan_type, 'api')
check('大小写不算差异',
  findTemplatePlan('https://TOKEN-PLAN.CN-BEIJING.MAAS.ALIYUNCS.COM')?.plan.plan_type, 'token_plan')
check('未登记过的地址反查不到（不显示套餐下拉）', findTemplatePlan('http://127.0.0.1:8787/v1'), null)
check('空 base_url 不误配「自定义」模板', findTemplatePlan(''), null)

console.log('=== 13 key × 域名配对提示（百炼不能被 MiMo 的规则带偏）===')
checkTrue('sk-sp- 配按量域名 ⇒ 提示改 Token Plan 域名',
  keyHostHint('sk-sp-x', 'https://dashscope.aliyuncs.com/compatible-mode/v1/models')
    .includes('token-plan.cn-beijing.maas.aliyuncs.com'))
checkTrue('sk- 配 Token Plan 域名 ⇒ 提示改按量域名',
  keyHostHint('sk-x', 'https://token-plan.cn-beijing.maas.aliyuncs.com/compatible-mode/v1/models')
    .includes('dashscope.aliyuncs.com'))
check('sk-sp- 配 Token Plan 域名 ⇒ 配对正确，不提示',
  keyHostHint('sk-sp-x', 'https://token-plan.cn-beijing.maas.aliyuncs.com/compatible-mode/v1/models'), '')
checkTrue('MiMo 原规则未受影响（sk- 配 token-plan-cn）',
  keyHostHint('sk-x', 'https://token-plan-cn.xiaomimimo.com/v1/models').includes('api.xiaomimimo.com'))
checkTrue('MiMo 原规则未受影响（tp- 配 api 域名）',
  keyHostHint('tp-x', 'https://api.xiaomimimo.com/v1/models').includes('token-plan-cn.xiaomimimo.com'))

console.log(`\n${failed === 0 ? 'ALL PASS' : 'HAS FAILURE'}  (PASS=${passed} FAIL=${failed})`)
process.exit(failed === 0 ? 0 : 1)
// 跑法（webui 目录下，两步：先用项目自带的 esbuild 打包，再 node 跑）：
//   ./node_modules/.bin/esbuild selftest-settings.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/settings_selftest.bundle.mjs && node tmp/settings_selftest.bundle.mjs
//
// 为什么不直接 `node selftest-settings.mjs`：
//   ① webui/package.json 没有 "type":"module" ⇒ Node 会把 src 下的 .js 当 CJS，
//      import 里的 `export` 直接语法错（加 --experimental-default-type=module 也不行）；
//   ② 那面还有一层：Node 的 ESM **不给 .js 补扩展名**，而 src 里全是 `from './bridge'`
//      这种无后缀写法 ⇒ 即使按 ESM 加载也会 ERR_MODULE_NOT_FOUND。
//   打包器（vite 用的就是 esbuild）顺手把这两件事都解决了，与真实构建同口径。
//
//   1) normalizeSettingsTab('models') ⇒ 'models'
//   2) normalizeSettingsTab('nope')   ⇒ 'general'（默认值）
//   3) normalizeSettingsTab('') / undefined ⇒ 'general'
//   4) isKnownSettingsTab 对三个已知 id 均 true、对未知 false
//   5) providerApi 的入参折叠 camelCase → snake_case
//   6) 无桥时 providerApi 走 mock 且不抛异常
//   7) chat_start 第 3 参载荷（chatStartExtra）：model_ref / images / queue_ids / insert_msg
//   8) 「上下文」页签（compress.yaml 编辑 + 压缩测试台）：页签契约 + 桥命令名 + 无桥时报错
//
