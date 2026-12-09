// runtime.js —— 语言与版本（Runtime Manager）桥命令封装（12 条）+ 作用域表 / 后台任务轮询。
// 命令名与 C++ 侧逐字一致（契约见 doc/product/official/app/runtime_manager.md §十）；安装一律交后端下载管理器。
// 🔴 刷新 / 扫描走「起任务 + 轮询结果」；安装进度 / 安装事件 / 体积文案都由后端给，前端只渲染。
import { bridgeAvailable, callGlobalBridge } from './bridge'

// 作用域分段（文案走 i18n：runtime.scope.global / runtime.scope.project）。
export const RT_SCOPES = [{ key: 'global' }, { key: 'project' }]

const RT_TIMEOUT_MS = 8000
// 轮询后台任务的间隔（毫秒）与最长等待（毫秒）。
const RT_POLL_MS = 500
const RT_POLL_MAX_MS = 180000

function ensureBridge() {
  if (!bridgeAvailable()) throw new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）')
}

function rejectIfFailed(res, cmd) {
  if (res && typeof res === 'object' && res.ok === false) {
    throw new Error(res.msg || `${cmd} 被后端拒绝`)
  }
  return res
}

/** 轮询一个后台任务直到结束；返回后端的最终结果（done=true）。 */
export async function rtWaitJob(fetchResult, { intervalMs = RT_POLL_MS, maxMs = RT_POLL_MAX_MS } = {}) {
  const deadline = Date.now() + maxMs
  for (;;) {
    const res = await fetchResult()
    if (res && res.done) return res
    if (Date.now() > deadline) throw new Error('任务等待超时')
    await new Promise((r) => setTimeout(r, intervalMs))
  }
}

/** 列出语言与版本快照（读后端本地缓存，本命令不发网络请求）。
 * 参数：sinceEventId = 已看过的安装事件 id（后端只回更新的事件，避免重复提示）。 */
export async function rtList({ scope, projectPath, sinceEventId } = {}) {
  ensureBridge()
  const params = { scope: scope || 'global' }
  if (params.scope === 'project' && projectPath) params.project_path = String(projectPath)
  if (sinceEventId) params.since_event_id = Number(sinceEventId) || 0
  return rejectIfFailed(await callGlobalBridge('runtime_list', params, RT_TIMEOUT_MS), 'runtime_list')
}

/** 切换某语言的当前版本（立即生效，重写 shim）。 */
export async function rtActivate({ lang, version, scope, projectPath } = {}) {
  ensureBridge()
  const params = { lang: String(lang || ''), version: String(version || '') }
  if (scope) params.scope = scope
  if (scope === 'project' && projectPath) params.project_path = String(projectPath)
  return rejectIfFailed(await callGlobalBridge('runtime_activate', params, RT_TIMEOUT_MS), 'runtime_activate')
}

/** 发起安装（入队到后端下载管理器，前端不自己下载）。 */
export async function rtInstall({ lang, version } = {}) {
  ensureBridge()
  const params = { lang: String(lang || ''), version: String(version || '') }
  return rejectIfFailed(await callGlobalBridge('runtime_install', params, RT_TIMEOUT_MS), 'runtime_install')
}

/** 删除一个已安装版本（后端起后台任务，**立即回** job_id；删目录树很慢，不在前端等）。
 * 当前版本由后端拒绝（回包里带原因）。 */
export async function rtRemove({ lang, version } = {}) {
  ensureBridge()
  const params = { lang: String(lang || ''), version: String(version || '') }
  return rejectIfFailed(await callGlobalBridge('runtime_remove', params, RT_TIMEOUT_MS), 'runtime_remove')
}

/** 取删除任务结果：done=false 表示还在跑；完成时 success=false ⇒ err 有原因。 */
export async function rtRemoveResult({ jobId } = {}) {
  ensureBridge()
  const params = { job_id: Number(jobId) || 0 }
  return rejectIfFailed(await callGlobalBridge('runtime_remove_result', params, RT_TIMEOUT_MS), 'runtime_remove_result')
}

/** 发起刷新版本列表（后端起后台任务，**立即回** job_id；网络 IO 不在前端等）。
 * 给了 lang ⇒ 只刷这一门语言（每个语言页签各有一个刷新按钮）；不给 ⇒ 刷全部。 */
export async function rtRefresh({ lang } = {}) {
  ensureBridge()
  const params = lang ? { lang: String(lang) } : {}
  return rejectIfFailed(await callGlobalBridge('runtime_refresh', params, RT_TIMEOUT_MS), 'runtime_refresh')
}

/** 取刷新任务结果：done=false 表示还在跑。 */
export async function rtRefreshResult({ jobId } = {}) {
  ensureBridge()
  const params = { job_id: Number(jobId) || 0 }
  return rejectIfFailed(await callGlobalBridge('runtime_refresh_result', params, RT_TIMEOUT_MS), 'runtime_refresh_result')
}

/** 重新扫描系统里已装的语言环境（给了 lang ⇒ 只扫这一门；不给 ⇒ 全扫）。 */
export async function rtScanSystem({ lang } = {}) {
  ensureBridge()
  const params = lang ? { lang: String(lang) } : {}
  return rejectIfFailed(await callGlobalBridge('runtime_scan_system', params, RT_TIMEOUT_MS), 'runtime_scan_system')
}

/** 取系统扫描任务结果：done=false 表示还在跑。 */
export async function rtScanSystemResult({ jobId } = {}) {
  ensureBridge()
  const params = { job_id: Number(jobId) || 0 }
  return rejectIfFailed(await callGlobalBridge('runtime_scan_system_result', params, RT_TIMEOUT_MS), 'runtime_scan_system_result')
}

/** 扫描本地多版本环境（给了 lang ⇒ 只扫这一门；不给 ⇒ 全扫）。
 * 后端起后台任务，立即回 { job_id }；用 rtScanLocalResult 取结果。 */
export async function rtScanLocal({ lang } = {}) {
  ensureBridge()
  const params = lang ? { lang: String(lang) } : {}
  return rejectIfFailed(await callGlobalBridge('runtime_scan_local', params, RT_TIMEOUT_MS), 'runtime_scan_local')
}

/** 取本地扫描任务结果：done=false 表示还在跑；完成时 langs = { <lang>: [{id,version,dir,exe_path,flavor}] }。 */
export async function rtScanLocalResult({ jobId } = {}) {
  ensureBridge()
  const params = { job_id: Number(jobId) || 0 }
  return rejectIfFailed(await callGlobalBridge('runtime_scan_local_result', params, RT_TIMEOUT_MS), 'runtime_scan_local_result')
}

/** 切换到本地已装环境（按环境数字 ID；不动 memoc 托管的那份）。 */
export async function rtActivateLocal({ lang, envId, scope, projectPath } = {}) {
  ensureBridge()
  const params = { lang: String(lang || ''), env_id: Number(envId) }
  if (scope) params.scope = scope
  if (scope === 'project' && projectPath) params.project_path = String(projectPath)
  return rejectIfFailed(await callGlobalBridge('runtime_activate', params, RT_TIMEOUT_MS), 'runtime_activate')
}

/** 添加一种语言（catalog 里尚未添加的）。 */
export async function rtAdd({ lang } = {}) {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge('runtime_add', { lang: String(lang || '') }, RT_TIMEOUT_MS), 'runtime_add')
}

/** 清理未使用的已安装版本（保留当前激活的版本；后端起后台任务，**立即回** job_id）。 */
export async function rtCleanup() {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge('runtime_cleanup', {}, RT_TIMEOUT_MS), 'runtime_cleanup')
}

/** 取清理任务结果：done=false 表示还在跑；完成时 removed = 删掉的版本数。 */
export async function rtCleanupResult({ jobId } = {}) {
  ensureBridge()
  const params = { job_id: Number(jobId) || 0 }
  return rejectIfFailed(await callGlobalBridge('runtime_cleanup_result', params, RT_TIMEOUT_MS), 'runtime_cleanup_result')
}
