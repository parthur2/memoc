// download.js —— 全局下载管理：桥命令封装（7 条）+ 状态归类 / 尺寸格式化。
// 命令名与 C++ 侧逐字一致（契约见 doc/product/official/app/download_engine.md）。
import { bridgeAvailable, callGlobalBridge } from './bridge'

export const DL_CMD = {
  list: 'download_list',
  enqueue: 'download_enqueue',
  pause: 'download_pause',
  resume: 'download_resume',
  remove: 'download_delete',
  clearTrash: 'download_clear_trash',
  open: 'download_open',
}

const DL_TIMEOUT_MS = 8000
const EMPTY = []

// 三个分类 tab（文案 / 空态文案逐字取自 doc/product/official/app/download_engine.md）。
export const DL_TABS = [
  { key: 'active', label: '下载中', empty: '暂无下载' },
  { key: 'done', label: '已完成', empty: '暂无已完成' },
  { key: 'trash', label: '垃圾箱', empty: '垃圾箱是空的' },
]

// 状态字（只有排队 / 下载中 / 已暂停 / 失败这四种有状态字）。
export const DL_STATE_LABEL = {
  queued: '排队中',
  running: '下载中',
  paused: '已暂停',
  failed: '下载失败',
}

function ensureBridge() {
  if (!bridgeAvailable()) throw new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）')
}

function rejectIfFailed(res, cmd) {
  if (res && typeof res === 'object' && res.ok === false) {
    throw new Error(res.msg || `${cmd} 被后端拒绝`)
  }
  return res
}

// 分类：下载中 = queued/running/paused/failed；已完成 = completed；垃圾箱 = trashed。
export function dlCategoryOf(item) {
  const s = item && item.state
  if (s === 'completed') return 'done'
  if (s === 'trashed') return 'trash'
  return 'active'
}

// 活动任务数（页签徽标用）= 下载中分类的条数。
export function dlActiveCount(items) {
  return (items || EMPTY).filter((it) => dlCategoryOf(it) === 'active').length
}

// 状态字（没有状态字的状态返回空串）。
export function dlStateLabel(item) {
  return DL_STATE_LABEL[(item && item.state) || ''] || ''
}

// 字节 → 人类可读（1024 进制；B 不带小数，其余一位小数）。
export function dlFormatBytes(n) {
  const v = Number(n)
  if (!isFinite(v) || v <= 0) return ''
  const units = ['B', 'KB', 'MB', 'GB', 'TB']
  let i = 0
  let x = v
  while (x >= 1024 && i < units.length - 1) { x /= 1024; i += 1 }
  return i === 0 ? `${Math.round(x)} ${units[i]}` : `${x.toFixed(1)} ${units[i]}`
}

// 速度 → 「1.2 MB/s」（没有速度时返回空串）。
export function dlFormatSpeed(n) {
  const s = dlFormatBytes(n)
  return s ? `${s}/s` : ''
}

/** 列出全部下载记录（下载页 1s 轮询用）。 */
export async function dlList() {
  ensureBridge()
  const res = rejectIfFailed(await callGlobalBridge(DL_CMD.list, {}, DL_TIMEOUT_MS), DL_CMD.list)
  return Array.isArray(res?.items) ? res.items : EMPTY
}

/** 入队一个新下载（url 必填；文件名 / 标签 / 预期大小可选）。 */
export async function dlEnqueue({ url, fileName, tag, expectedSize } = {}) {
  ensureBridge()
  const params = { url: String(url || '') }
  if (fileName) params.file_name = String(fileName)
  if (tag) params.tag = String(tag)
  if (expectedSize) params.expected_size = Number(expectedSize)
  return rejectIfFailed(await callGlobalBridge(DL_CMD.enqueue, params, DL_TIMEOUT_MS), DL_CMD.enqueue)
}

/** 暂停一个任务（保留已下字节）。 */
export async function dlPause(id) {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge(DL_CMD.pause, { id: Number(id) }, DL_TIMEOUT_MS), DL_CMD.pause)
}

/** 继续一个任务（断点续传；失败行「重试」也走这条）。 */
export async function dlResume(id) {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge(DL_CMD.resume, { id: Number(id) }, DL_TIMEOUT_MS), DL_CMD.resume)
}

/** 删除一个任务：deleteFile 为真连本地文件一起删，否则只删列表（两者都先进垃圾箱）。 */
export async function dlDelete(id, deleteFile) {
  ensureBridge()
  const params = { id: Number(id), delete_file: !!deleteFile }
  return rejectIfFailed(await callGlobalBridge(DL_CMD.remove, params, DL_TIMEOUT_MS), DL_CMD.remove)
}

/** 清空垃圾箱（只清记录；本地文件按删除时的选择早已定去留，这里不碰）。 */
export async function dlClearTrash() {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge(DL_CMD.clearTrash, {}, DL_TIMEOUT_MS), DL_CMD.clearTrash)
}

/** 在资源管理器里打开该条目的所在目录。 */
export async function dlOpen(id) {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge(DL_CMD.open, { id: Number(id) }, DL_TIMEOUT_MS), DL_CMD.open)
}
