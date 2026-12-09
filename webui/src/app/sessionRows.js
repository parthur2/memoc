// webui/src/app/sessionRows.js —— 一次会话回灌要用的**五份库内数据**（工具行 / 步骤 / 日志 / 树 / 子 Agent）。
// 从 useAppActions.js 拆出（单文件 30KB 红线）：只负责「取数 + 各条容错」，不碰组件状态。
import { loadSessionLogs, loadSessionSubagents, loadSessionTaskSteps, loadSessionTree } from '../lib/projects'
import { dbLogsToLogRows, DB_LOG_TYPES, DB_LOG_MAX } from '../lib/logRows'
import { toolLogsToFeedRows, toolLogsToAlertRows } from '../lib/toolLogRows'

// 取一份会话的五份库内数据。
// 参数：session = 会话条目（要 project_id）；cid = 会话 id。返回：{ logs, tasksteps, dbLogs, tree, subs }。
// 🔴 五条各自容错：取不到只降级对应面板，绝不挡住会话打开（也不挡住后面的切回对账）。
export async function fetchSessionRows(session, cid) {
  const [logs, ts, dbLogs, tree, subs] = await Promise.all([
    loadSessionLogs({
      projectId: session.project_id,
      conversationId: cid,
      // 🔴 一并取 oplogs 的 error / warn 行（失败日志现在真的进 oplogs 表了）
      //    ⇒ 「警告/错误」页签显示的是**库里的历史**，不是只有本次进程内的事件。
      //    'tool'/'mcp' 仍要（工具行的入参/失败原因在 toolcalls 表里）。
      types: ['tool', 'mcp', 'error', 'warn'],
    }).catch((e) => {
      // eslint-disable-next-line no-console
      console.warn('[app] load_session_logs（工具行）失败（工具行不恢复，不影响会话）:', e?.message)
      return []
    }),
    // 步骤清单取不到只影响面板显示，不影响会话打开（与工具行同口径：静默 + 留痕）。
    loadSessionTaskSteps({ projectId: session.project_id, conversationId: cid })
      .catch((e) => {
        // eslint-disable-next-line no-console
        console.warn('[app] load_session_tasksteps 失败（任务步骤面板不更新，不影响会话）:', e?.message)
        return { tasksteps: '' }
      }),
    // 日志页的历史行：全类型 + 限量（最近的 DB_LOG_MAX 行）。
    loadSessionLogs({
      projectId: session.project_id,
      conversationId: cid,
      types: DB_LOG_TYPES,
      max: DB_LOG_MAX,
    }).catch((e) => {
      // eslint-disable-next-line no-console
      console.warn('[app] load_session_logs（全类型）失败（日志页只有实时行，不影响会话）:', e?.message)
      return []
    }),
    // 日志页的层级树：消息 → 轮次 → 明细（保留父子关系）。
    loadSessionTree({ projectId: session.project_id, conversationId: cid })
      .catch((e) => {
        // eslint-disable-next-line no-console
        console.warn('[app] load_session_tree 失败（日志页降级成平铺视图，不影响会话）:', e?.message)
        return null
      }),
    // 子 Agent 的历史对话：调度工具卡里那段记录（切换会话后不丢）。
    loadSessionSubagents({ projectId: session.project_id, conversationId: cid })
      .catch((e) => {
        // eslint-disable-next-line no-console
        console.warn('[app] load_session_subagents 失败（子 Agent 历史不恢复，不影响会话）:', e?.message)
        return { agents: [] }
      }),
  ])
  return { logs, tasksteps: ts.tasksteps, dbLogs, tree, subs: subs.agents || [] }
}

// 五份库内数据 → hydrateFeed 的载荷（工具行 / 日志行 / 告警行 / 树 / 子 Agent / 步骤）。
// 参数：rows = fetchSessionRows 的返回。返回：hydrateFeed 的载荷对象。
export function toHydrateRows(rows) {
  const feedRows = { feed: toolLogsToFeedRows(rows.logs), logs: dbLogsToLogRows(rows.dbLogs) }
  // 告警行（oplogs 的 error/warn + 失败的工具行）也一并回灌。
  feedRows.alerts = toolLogsToAlertRows(rows.logs)
  if (rows.tree) feedRows.tree = rows.tree
  // 子 Agent 的历史对话（按父调度工具卡归组）—— 切换会话后不丢。
  feedRows.subs = rows.subs || []
  feedRows.tasksteps = rows.tasksteps
  return feedRows
}
