// selftest-runtime.mjs —— 「语言与版本」浮层契约自检
// 覆盖：横向语言页签 / 每语言刷新 / 两张卡（已安装·可安装）/ 数字 ID / 家族标签 / 本地环境搜索 / 浮层自适应。
// 用法见 test/index.md（esbuild 打包 + node 跑）。
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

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

function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'runtime', 'RuntimeManager.jsx'))) return c
  }
  return path.resolve(here, '..')
}

function repoRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'midware', 'project', 'project_bridge_runtime.cpp'))) return c
  }
  return path.resolve(here, '..')
}

const readSrc = (rel) => fs.readFileSync(path.join(webuiRoot(), rel), 'utf8')
const readRepo = (rel) => fs.readFileSync(path.join(repoRoot(), rel), 'utf8')

console.log('=== 12 「语言与版本」浮层（Runtime Manager）===')

const viewSrc = readSrc('src/components/runtime/RuntimeManager.jsx')
const libSrc = readSrc('src/lib/runtime.js')
const scssSrc = readSrc('src/styles/zone/runtime.scss')
const modalSrc = readSrc('src/components/zone/overlays/Modal.jsx')
const i18nSrc = readSrc('src/lib/i18n.js')
const dictZhSrc = readSrc('src/lib/i18n_zh.js')
const dictEnSrc = readSrc('src/lib/i18n_en.js')
const genSrc = readSrc('src/components/settings/GeneralSettings.jsx')
const cfgFormSrc = readSrc('src/components/settings/useUiConfigForm.js')
const menuSrc = readSrc('src/components/settings/menu.js')
const bridgeSrc = readRepo('src/midware/project/project_bridge_runtime.cpp')
const dispatchSrc = readRepo('src/midware/project/project_bridge.cpp')
const mgrSrc = readRepo('src/midware/runtime/runtime_manager.cpp')
const envsSrc = readRepo('src/midware/runtime/runtime_envs.cpp')
const localSrc = readRepo('src/midware/runtime/runtime_local.cpp')
const typesSrc = readRepo('src/midware/runtime/runtime_types.h')
const catalogSrc = readRepo('src/.memoc/runtime_catalog.yaml')
const jobsSrc = readRepo('src/midware/runtime/runtime_jobs.cpp')
const jobsHdrSrc = readRepo('src/midware/runtime/runtime_jobs.h')
const eventsHdrSrc = readRepo('src/midware/runtime/runtime_events.h')
const progressSrc = readRepo('src/midware/runtime/runtime_progress.cpp')
const sourcesSrc = readRepo('src/midware/runtime/runtime_sources.cpp')
const uiConfigSrc = readRepo('src/midware/config/ui_config.cpp')

// 12.1 横向页签 + 每语言刷新。
checkTrue('浮层里有语言页签条', viewSrc.includes('rt-tabs'))
checkTrue('页签按语言渲染（一门一个）', viewSrc.includes('role="tablist"') && viewSrc.includes('rt-tab-${l.id}'))
checkTrue('页签第一行有「刷新版本列表」按钮', viewSrc.includes('rt-refresh-lang') && viewSrc.includes("t('runtime.refresh')"))
checkTrue('刷新按语言调用（带 lang 参数）', viewSrc.includes('rtRefresh({ lang: langId })'))
checkTrue('后端 runtime_refresh 收 lang 参数', bridgeSrc.includes('startRefresh(getStr(a, "lang")'))
checkTrue('底部工具条没有全局刷新按钮', !/function FootBar[\s\S]*?runtime\.refresh/.test(viewSrc))

// 12.2 两张卡：已安装 / 可安装。
checkTrue('有「已安装」卡', viewSrc.includes('rt-card-installed') && viewSrc.includes("t('runtime.installed')"))
checkTrue('有「可安装」卡', viewSrc.includes('rt-card-avail') && viewSrc.includes("t('runtime.available')"))
checkTrue('已安装卡按 installed 字段分流', /\.filter\(\(v\) => v\.installed\)/.test(viewSrc))
checkTrue('可安装卡按未安装分流', /\.filter\(\(v\) => !v\.installed\)/.test(viewSrc))
checkTrue('已安装卡用显式类名区分（不再用 first-of-type）', viewSrc.includes('variant="installed"') && viewSrc.includes('rt-card ${variant}'))
checkTrue('已安装卡滚动区固定 200px', /\.rt-card\.installed \.rt-card-b \{[^}]*height: 200px/.test(scssSrc))
checkTrue('已安装卡不被 flex 压扁', /\.rt-card\.installed \{[^}]*flex: 0 0 auto/.test(scssSrc))
checkTrue('可安装卡占满剩余高度', /\.rt-card\.avail \{[^}]*flex: 1 1 auto/.test(scssSrc))
checkTrue('卡片内容区独立滚动', /\.rt-card-b \{[^}]*overflow-y: auto/.test(scssSrc))

// 12.3 数字 ID + 家族标签 + 本地环境行。
checkTrue('本地环境行有数字 ID', viewSrc.includes('rt-env-id') && viewSrc.includes('#{env.id}'))
checkTrue('本地环境行有「切换」按钮', viewSrc.includes('rt-switch-local') && viewSrc.includes("t('runtime.switch')"))
checkTrue('家族标签存在（C++ 编译器家族）', viewSrc.includes('rt-flav') && viewSrc.includes('env.flavor'))
checkTrue('来源标签区分本地与内置', viewSrc.includes("source === 'local'") && viewSrc.includes("t('runtime.builtin')"))
checkTrue('本地环境行展示目录路径', viewSrc.includes('rt-path') && viewSrc.includes('env.dir'))

// 12.4 「搜索本地」动作。
checkTrue('语言头有「搜索本地」按钮', viewSrc.includes('rt-scan-local') && viewSrc.includes("t('runtime.scan_local')"))
checkTrue('前端有扫描本地环境的桥封装', libSrc.includes('rtScanLocal') && libSrc.includes('runtime_scan_local'))
checkTrue('后端派发 runtime_scan_local', dispatchSrc.includes('"runtime_scan_local"'))
checkTrue('切换本地环境用 env_id 走 runtime_activate', libSrc.includes('env_id') && libSrc.includes("'runtime_activate'"))
checkTrue('后端 runtime_activate 认 env_id', bridgeSrc.includes('env_id') && bridgeSrc.includes('activateLocal'))

// 12.5 浮层随窗口自适应。
checkTrue('前端按窗口算浮层尺寸', viewSrc.includes('runtimeModalSize') && viewSrc.includes('innerWidth'))
checkTrue('宽度口径 80%（窄窗 90%）', /narrow \? 0\.9 : 0\.8/.test(viewSrc))
checkTrue('宽度上限 760px', /Math\.min\(760/.test(viewSrc))
checkTrue('高度口径 90%', /winH \* 0\.9/.test(viewSrc))
checkTrue('Modal 支持 height 属性', modalSrc.includes('height') && modalSrc.includes('style={{ width, height }}'))

// 12.6 后端：环境登记表 + 本地扫描。
checkTrue('有环境登记表模块', envsSrc.includes('EnvRegistry') && typesSrc.includes('EnvEntry'))
checkTrue('ID 按目录唯一（复用同目录）', envsSrc.includes('normDir(e.dir) != key') && envsSrc.includes('return e.id'))
checkTrue('激活态可存数字 ID', typesSrc.includes('EnvEntry') && mgrSrc.includes('activateLocal'))
checkTrue('有本地多版本扫描模块', localSrc.includes('scanLocalEnvs'))
checkTrue('本地版本号从可执行文件读（不靠目录名猜）', localSrc.includes('readExeVersion') && localSrc.includes('readExeVersion(exe, def)'))
checkTrue('catalog 有 local_roots 字段', catalogSrc.includes('local_roots'))
checkTrue('catalog 有 java / rust / qt', catalogSrc.includes('java:') && catalogSrc.includes('rust:') && catalogSrc.includes('qt:'))

// 12.7 刷新 / 扫描 / 删除 / 清理改异步（用户 2026-10-28：刷新版本列表卡 UI 界面）。
checkTrue('前端不再等 120s（长超时已删）', !libSrc.includes('120000') && !libSrc.includes('RT_REFRESH_TIMEOUT_MS'))
checkTrue('刷新起任务拿 job_id', libSrc.includes('rtRefreshResult') && libSrc.includes('runtime_refresh_result'))
checkTrue('本地扫描也是起任务 + 轮询', libSrc.includes('rtScanLocalResult') && libSrc.includes('runtime_scan_local_result'))
checkTrue('删除也是起任务 + 轮询', libSrc.includes('rtRemoveResult') && libSrc.includes('runtime_remove_result'))
checkTrue('清理也是起任务 + 轮询', libSrc.includes('rtCleanupResult') && libSrc.includes('runtime_cleanup_result'))
checkTrue('有统一的轮询等待器', libSrc.includes('rtWaitJob') && libSrc.includes('res.done'))
checkTrue('后端有后台任务表', jobsHdrSrc.includes('class RuntimeJobs') && jobsHdrSrc.includes('struct JobState'))
checkTrue('后端任务跑在独立线程', jobsSrc.includes('std::thread'))
checkTrue('桥命令立即回 job_id', bridgeSrc.includes('startRefresh') && bridgeSrc.includes('job_id'))
checkTrue('五条 result 命令都派发', dispatchSrc.includes('"runtime_refresh_result"') &&
  dispatchSrc.includes('"runtime_scan_local_result"') && dispatchSrc.includes('"runtime_scan_system_result"') &&
  dispatchSrc.includes('"runtime_remove_result"') && dispatchSrc.includes('"runtime_cleanup_result"'))
checkTrue('删除结果用 success 字段（ok 会被回包封装覆盖成 true）',
  bridgeSrc.includes('o.obj["success"]') && !bridgeSrc.includes('o.obj["ok"] = boolean(st.ok)'))

// 12.8 按钮 loading / 锁定态。
checkTrue('刷新按钮按语言记 busy', viewSrc.includes('busy.refresh === lang.id'))
checkTrue('扫描按钮按语言记 busy', viewSrc.includes('busy.scan === lang.id'))
checkTrue('刷新中有转圈图标', viewSrc.includes('rt-spin') && viewSrc.includes('refreshing ?'))
checkTrue('删除 / 安装 / 启用 各有 busy 态', viewSrc.includes('busy.remove === key') &&
  viewSrc.includes('busy.install === key') && viewSrc.includes('busy.activate === key'))
checkTrue('清理按钮有 busy 态', viewSrc.includes('busy.cleanup'))
checkTrue('耗时期间锁定版本行动作', viewSrc.includes('disabled={locked}') && viewSrc.includes('locked={locked}'))
checkTrue('耗时期间锁定底部工具条', /FootBar[\s\S]*?locked={locked}/.test(viewSrc))
checkTrue('锁定态由忙碌槽位派生', viewSrc.includes('LOCK_SLOTS.some((slot) => !!busy[slot])'))

// 12.9 前端不该再有业务判定（进度聚合 / 安装事件判定 / 体积格式化都归后端）。
checkTrue('前端没有下载进度聚合器', !libSrc.includes('rtBuildProgressMap'))
checkTrue('前端没有安装事件快照比对', !viewSrc.includes('reportInstallEvents') && !viewSrc.includes('snapshotOf'))
checkTrue('前端没有下载态判定', !viewSrc.includes('isInstalling'))
checkTrue('前端不再每秒拉下载列表', !viewSrc.includes('dlList') && !viewSrc.includes("from '../../lib/download'"))
checkTrue('前端不再自己格式化体积', !viewSrc.includes('rtFormatBytes') && !libSrc.includes('rtFormatBytes'))
checkTrue('后端版本行带安装百分比', bridgeSrc.includes('install_percent') && bridgeSrc.includes('installPercent'))
checkTrue('后端版本行带体积文案', bridgeSrc.includes('size_text') && bridgeSrc.includes('formatBytes'))
checkTrue('后端 runtime_list 回安装事件', bridgeSrc.includes('since_event_id') && bridgeSrc.includes('events'))
checkTrue('后端有安装事件队列', eventsHdrSrc.includes('class InstallEvents') && eventsHdrSrc.includes('struct InstallEvent'))
checkTrue('前端按事件游标拉增量', libSrc.includes('since_event_id') && viewSrc.includes('sinceEventId'))
checkTrue('前端直接显示后端给的体积', viewSrc.includes('v.size_text'))
checkTrue('前端直接显示后端给的百分比', viewSrc.includes('v.install_percent'))
checkTrue('前端按后端给的状态判定在装', viewSrc.includes("v.install_state === 'downloading'"))
checkTrue('后端按 tag 聚合下载进度', progressSrc.includes('downloadProgressMap') && progressSrc.includes('r.tag.rfind'))

// 12.10 多语言：界面语言设置 + 语言决定版本源（用户 2026-10-28：刷新失败 / 设定默认语言增加多语言设置）。
checkTrue('有 i18n 框架（取文案 + 订阅切换）', i18nSrc.includes('export function t(') &&
  i18nSrc.includes('export function setLang(') && i18nSrc.includes('export function onLangChange('))
checkTrue('缺 key 回退中文', i18nSrc.includes('DICTS[DEFAULT_LANG]'))
checkTrue('中英字典都在', dictZhSrc.includes('DICT_ZH') && dictEnSrc.includes('DICT_EN'))
checkTrue('英文字典有刷新失败的原因码文案', dictEnSrc.includes('runtime.fail.github_rate_limit') &&
  dictZhSrc.includes('runtime.fail.github_rate_limit'))
checkTrue('通用设置有「语言」选项（中文 / English）', genSrc.includes("'ui.language'") &&
  genSrc.includes("options: ['zh', 'en']"))
checkTrue('语言保存后立即生效', cfgFormSrc.includes('setLang(') && cfgFormSrc.includes('LANG_KEY'))
checkTrue('设置菜单走 i18n key', menuSrc.includes('labelKey') && menuSrc.includes('settings.menu.general'))
checkTrue('后端 base_config 认 ui.language', uiConfigSrc.includes('"ui.language"') && uiConfigSrc.includes('{"zh", "en"}'))
checkTrue('刷新时把界面语言传给后端', bridgeSrc.includes('ui.language') && bridgeSrc.includes('startRefresh(getStr(a, "lang"), uiLang)'))
checkTrue('catalog 有版本源优先级表（语言 → 源顺序）', catalogSrc.includes('source_priority:') &&
  catalogSrc.includes('- cn') && catalogSrc.includes('- origin'))
checkTrue('catalog 有国内镜像源声明', catalogSrc.includes('version_sources:') &&
  catalogSrc.includes('sourceforge.net/projects/winlibs-mingw/files'))
checkTrue('后端逐源合并去重', sourcesSrc.includes('fetchMerged') && sourcesSrc.includes('mergeInto'))
checkTrue('后端按优先级排候选源', sourcesSrc.includes('sortByPriority') && sourcesSrc.includes('orderedSources'))
checkTrue('GitHub 限流有专门原因码', readRepo('src/midware/runtime/runtime_versions.cpp').includes('github_rate_limit'))
checkTrue('刷新失败项带原因码', bridgeSrc.includes('fo.obj["code"]') && bridgeSrc.includes('fo.obj["message"]'))
checkTrue('刷新 toast 成功与失败分开报', viewSrc.includes("t('runtime.toast.refresh_failed'") &&
  viewSrc.includes("t('runtime.toast.refreshed')") && !viewSrc.includes('刷新失败）'))

console.log(`\n${failed === 0 ? 'ALL PASS' : 'HAS FAILURE'}  (PASS=${passed} FAIL=${failed})`)
process.exit(failed === 0 ? 0 : 1)
