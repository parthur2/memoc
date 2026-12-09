// projects/commandsSystem.js —— 系统杂项命令（open_external / sweep_now / purge / 窗口标题）。
// 真源在后端：project_bridge 的命令表；前端只做参数搬运。
// 清扫类命令**真扫**（后端没有预估条数接口）⇒ 返回真实删除条数。

import { callGlobalBridge } from '../bridge'
import { callOrMock, throwIfFailed } from './commandsBase'

// 后端命令名: open_external { url } —— 用**系统默认浏览器**打开网址。
// 🔴 只有 markdown 链接的**右键菜单**会调它（用户显式动作）⇒ 内置浏览器自身的链接仍不可能逃出程序。
//   url 可以是 http/https 网址、mailto:/tel: 协议，或**本地 .html/.htm 文件的绝对路径**。
export async function openExternalUrl(url) {
  const res = await callOrMock('open_external', { url: String(url || '') },
    () => ({ ok: true, url: String(url || '') }))
  return throwIfFailed(res, 'open_external')
}

// 后端命令名: sweep_now { log_days?, session_days?, orphan_log_days? }（哨兵同上）
// 🔴 后端**没有**「预演 / 预估条数」接口（设计稿 §5.5 想要「先显示预计条数再执行」）——
//    调用方不得假造预估数；本函数就是**真扫**，返回真实删除条数。
export async function sweepNow({ logDays, sessionDays, orphanLogDays } = {}) {
  // —— 保留期清扫，手动触发（M11）。三个参数缺省时后端用 config.ui.yaml 的当前值。
  // → { ok, log_rows_deleted, sessions_deleted, log_dirs_trashed, vacuumed }。
  // 库打不开 → ok:false（如实回失败，不是「扫了 0 条」）⇒ throwIfFailed 会抛。
  const res = await callGlobalBridge('sweep_now', {
    log_days: logDays, session_days: sessionDays, orphan_log_days: orphanLogDays,
  })
  return throwIfFailed(res, 'sweep_now')
}

// 后端命令名: purge_deleted_sessions { project_id }（哨兵同上）
// —— 软删会话（is_delete=1）硬清（项目详情「清理残留数据」按钮，一键执行不确认）。
// 清 messagelist/roundlist/toolcalls/oplogs/subagentlist 五类行 **以及 conversationlist
export async function purgeDeletedSessions({ projectId } = {}) {
  // 会话行本身**（后端单事务、子表先删行最后删）。is_delete=0 的会话一行不动。
  // pid=0（inbox）合法。→ { ok, messagelist, roundlist, toolcalls, oplogs, subagentlist,
  // conversationlist, total }。
  const res = await callGlobalBridge('purge_deleted_sessions', { project_id: projectId || 0 })
  return throwIfFailed(res, 'purge_deleted_sessions')
}

// 后端命令名: set_window_project_title { project_name }（哨兵同上）
// —— 把窗口标题改成「memoc — <项目名>」。project_name 为空 ⇒ 只显示 "memoc"。
// 不 throw（改标题失败不该打断别的流程），返回原样结果供调用方按需处理。
export async function setWindowProjectTitle({ projectName } = {}) {
  // 窗口层未注册 sink（非 Windows / 未起窗口）时后端 no-op 但仍回 ok。
  return callOrMock('set_window_project_title', { project_name: projectName || '' },
    () => ({ ok: true, project_name: projectName || '' }))
}
