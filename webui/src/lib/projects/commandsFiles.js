// projects/commandsFiles.js —— 文件 / 目录命令（read_text_file / list_dir / search_project_files）。
// 🔴 这层**不走 callOrMock**：dev 预览（无壳）没有文件系统通道 ⇒ 如实抛错，不返回假内容。
// 真源在后端：project_bridge_fs 的命令表。

import { bridgeAvailable, callGlobalBridge } from '../bridge'
import { throwIfFailed } from './commandsBase'

// 后端命令名: read_text_file { project_id?, path, max_bytes? }（哨兵同上）
// 🔴 不走 callOrMock：浏览器 dev 预览（无壳）**没有**真实文件系统通道，此时**如实抛错**，
//    绝不返回一份编造的假文件内容 —— 假内容会被当成真文件塞进 prompt，比「预览里点不动」更坏。
export async function readTextFile({ projectId, path }) {
  // —— 本机文件访问这一层的命令，服务 Z5 的「@ 引用文件」。
  // 返回 { path(绝对), text, bytes, truncated }；文件不存在/不是普通文件/打不开 → throw（带 reason）。
  if (!bridgeAvailable()) {
    throw new Error('dev 预览无文件访问通道（本机文件读写需在 memoc 桌面壳内使用）')
  }
  const res = await callGlobalBridge('read_text_file', { project_id: projectId || 0, path })
  return throwIfFailed(res, 'read_text_file')
}

// 后端命令名: list_dir { path?, project_id?, max_entries?, offset? }（哨兵同上）
// —— 项目浏览工具（AuxPane）按需列目录子项。
// 🔴 不走 callOrMock：与 read_text_file 同纪律。dev 预览下**如实抛错**，让浏览器里 ProjectBrowser
export async function listDir({ path, projectId, maxEntries } = {}) {
  //   · project_id>0 且 path 缺省 → 列该项目根
  //   · path 存在 → 相对项目根或绝对路径（与 read_text_file 同款解析口径）
  //   · max_entries 缺省 = 2000（与后端默认一致）；超过会截断
  // 返回 { path(绝对), entries: [{n,d,s}], total, project_missing }。错误 reason：
  //   not_found / not_directory / missing_path → throw（由 ProjectBrowser 接 toast）。
  //    显出"dev 预览不可用"的缺口横幅（项目浏览工具无法在浏览器内演示），
  //    而不是显示一份看起来像真的假目录 —— 假目录会被用户当真操作点进去，然后发现全坏。
  if (!bridgeAvailable()) {
    throw new Error('dev 预览无文件访问通道（项目浏览需在 memoc 桌面壳内使用）')
  }
  const res = await callGlobalBridge('list_dir', {
    path: path || '',
    project_id: projectId || 0,
    max_entries: maxEntries || 0,
  })
  return throwIfFailed(res, 'list_dir')
}

// 后端命令名: search_project_files { project_id?, query, path?, max_results?, max_depth?, skip_dirs? }
// —— 项目浏览的「**全项目**文件名搜索」：递归遍历项目根，文件名（大小写无关）含 query 即命中。
// 🔴 与 list_dir 同纪律：dev 预览（无壳）没有文件系统通道 ⇒ 如实抛错，不返回假命中。
export async function searchProjectFiles({ projectId, query, path, maxResults, maxDepth, skipDirs } = {}) {
  // 返回 { root, matches:[{p(相对项目根), n, d, s}], total, truncated, scanned }。
  if (!bridgeAvailable()) {
    throw new Error('dev 预览无文件访问通道（项目浏览需在 memoc 桌面壳内使用）')
  }
  const res = await callGlobalBridge('search_project_files', {
    project_id: projectId || 0,
    query: query || '',
    path: path || '',
    max_results: maxResults || 0,
    max_depth: maxDepth || 0,
    skip_dirs: Array.isArray(skipDirs) ? skipDirs : [],
  })
  return throwIfFailed(res, 'search_project_files')
}

// 后端命令名: reveal_path { path } —— 在资源管理器中打开**文件所在目录**（文件则同时选中它）。
// 与 reveal_project（打开项目根）不同目标：项目浏览里「打开当前文件所在目录」用这条。
export async function revealPath({ path } = {}) {
  if (!bridgeAvailable()) {
    throw new Error('dev 预览无文件访问通道（打开资源管理器需在 memoc 桌面壳内使用）')
  }
  const res = await callGlobalBridge('reveal_path', { path: path || '' })
  return throwIfFailed(res, 'reveal_path')
}
