// webui/src/lib/bridge_core.js —— bridge 的 RPC 层：命令下发、pending 关联、会话管理、项目/工作区类命令。
// 外部一律从 ./lib/bridge 导入（本文件只被 bridge.js 门面与 bridge_chat.js 引用）。

let seq = 0
// 嵌套 pending 表：顶层 key = sessionId，value = Map<reqId, {resolve, reject}>
// 不再为每个 session 单独建 Map —— 顶层 Map 是懒初始化的
const pendingBySession = new Map()

function getPendingMap(sessionId) {
  let m = pendingBySession.get(sessionId)
  if (!m) { m = new Map(); pendingBySession.set(sessionId, m) }
  return m
}

// 清理某个 session 的全部 pending（destroy_session 时一次性 reject 掉）
export function _rejectAllPending(sessionId, reason = 'session destroyed') {
  const m = pendingBySession.get(sessionId)
  if (!m) return 0
  let n = 0
  for (const [reqId, p] of m.entries()) {
    try { p.reject(new Error(reason)) } catch (_) { /* ignore */ }
    m.delete(reqId)
    n++
  }
  pendingBySession.delete(sessionId)
  return n
}

export function bridgeAvailable() {
  return typeof window !== 'undefined' && typeof window.cppBridge === 'function'
}

// 所有 C++ 端命令的入口。强制第 5 个参数为 sessionId。
// a/b/c —— 命令的参数 1~3（exec 时是 lang/code/reqId；chat_start 时是 content/""/reqId；其余多为占位）
// reqId —— 该次调用的请求 id，前端自己生成（++seq），用于按 reqId 反向匹配回包
export function callBridge(cmd, a, b, c, sessionId) {
  // cmd   —— C++ 端注册的字符串命令（如 'create_session' / 'destroy_session' /
  //         'chat_start' / 'exec' / 'get_status' / 'get_proc_tree' 等）
  // sessionId —— 必填；C++ 端按它路由到 SessionEntry。未传会抛错（老代码兜底用 frame id 的
  //              fallback 由 C++ 端 jsbridge.cpp 处理，这里只是 JS 层校验）
  if (!sessionId) {
    throw new Error('[bridge] callBridge: sessionId is required (5th param). ' +
                    'Use createSession() first, then keep its id in component state.')
  }
  if (bridgeAvailable()) {
    window.cppBridge(cmd, a || '', b || '', c || '', sessionId)
    return true
  }
  return false
}

// 内部：在指定 session 注册一个 pending resolver（带超时）
// key 按 String(reqId) 归一 —— C++ 回包的 reqId 可能是 JSON number/string 两种形态，
// Map 键严格相等，不归一会导致 started 确认 / 回包 resolve 静默 miss。
export function registerPending(sessionId, reqId, resolve, reject, timeoutMs, timeoutMsg) {
  const key = String(reqId)
  const map = getPendingMap(sessionId)
  map.set(key, { resolve, reject })
  setTimeout(() => {
    if (map.delete(key)) reject(new Error(timeoutMsg))
  }, timeoutMs)
}

// 执行脚本，返回 Promise<{ ok, output, exitCode, sessionId, reqId, ... }>
// sessionId 必填（callBridge 已经强制），不传会抛错。
export function bridgeExec(lang, code, sessionId, timeout = 20000) {
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!callBridge('exec', lang, code, String(reqId), sessionId)) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    registerPending(sessionId, reqId, resolve, reject, timeout, '执行超时')
  })
}

// 原生进程树：C++ Toolhelp32 枚举全部进程 {pid,ppid,name,mem}
export function bridgeProcTree(sessionId, timeout = 8000) {
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!callBridge('get_proc_tree', '', '', String(reqId), sessionId)) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    registerPending(sessionId, reqId, resolve, reject, timeout, '查询超时')
  })
}

// —— C++ 会话管理（chatAgent / sessions 会用到） ——

// 创建一个 session：让 C++ 在 SessionRegistry 里登记一条 SessionEntry。
// sessionId 由前端生成（crypto.randomUUID），保证全局唯一。
// 返回 Promise<{ ok, sessionId }>
export function bridgeCreateSession(sessionId, timeout = 5000) {
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!callBridge('create_session', '', '', String(reqId), sessionId)) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    registerPending(sessionId, reqId, resolve, reject, timeout, 'create_session 超时')
  })
}

// 销毁一个 session：从 SessionRegistry 移除；本地 pending 表也一并清掉。
export function bridgeDestroySession(sessionId, timeout = 5000) {
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!callBridge('destroy_session', '', '', String(reqId), sessionId)) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    registerPending(sessionId, reqId, resolve, reject, timeout, 'destroy_session 超时')
    // 兜底：无论 C++ 是否成功回包，本地 pending 表里该 session 的请求都不再有意义
    // （destroy 后再收到旧 reqId 的回包会落到一个空 session 表，找不到 resolver 也不会泄漏）。
    // 这里不在这里清，因为 destroy 失败的 session 仍可能有别的请求在飞。
  })
}

// 列出会话：返回 Promise<{ ok, sessions: [{sessionId, task, started_at}], sessionId, ... }>
export function bridgeListSessions(sessionId, timeout = 5000) {
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!callBridge('list_sessions', '', '', String(reqId), sessionId)) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    registerPending(sessionId, reqId, resolve, reject, timeout, 'list_sessions 超时')
  })
}

// chat_status：F2 兜底轮询 —— 当 window.onCppEvent 主事件通道
//   —— 它是 RPC 回包信封（result 通道），不带事件 t 字段、也不派发事件（onCppResult 只按
//   {sessionId, reqId} settle pending），不会误伤 bridgeChatStart 的 finish 收口。
export function bridgeChatStatus(sessionId, timeout = 5000) {
  //   卡死（LLM 在跑但 token 永远不到）时，App.jsx 每 2s 调一次本接口拿当前会话状态。
  //   C++ 端回包形状：{ok:true, reqId, sessionId, status:'running'|'cancelling'|'idle',
  //                    current_task:'', started_at_ms, isRunning:true|false}
  //   失败回包：{ok:false, reqId, msg:'session not found' | ...}
  //   Promise 自身仍带 settled 守卫防止二次 settle（超时 reject 后回包晚到也不会再 resolve）。
  //   返回 Promise<{ ok:true, status, current_task, isRunning, ... }>；C++ 拒收（ok:false）
  //   时 reject 一个 Error(msg)，让前端区分「session 不存在」与「超时」。
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!callBridge('chat_status', '', '', String(reqId), sessionId)) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    // settled 守卫：registerPending 的超时 setTimeout 与 onCppResult 的 resolve 都会进，
    // 谁先到谁收口，后到的直接 no-op。即使同 reqId 来两次回包也只 resolve 一次。
    let settled = false
    const safeResolve = (val) => {
      if (settled) return
      settled = true
      resolve(val)
    }
    const safeReject = (err) => {
      if (settled) return
      settled = true
      reject(err)
    }
    // registerPending 内部按 String(reqId) 归一存到 pendingBySession，
    // 回包走 window.onCppResult 按 sessionId+reqId 路由到此处 resolve；
    // 超时走 registerPending 自己的 setTimeout 触发 reject。
    registerPending(sessionId, reqId, safeResolve, safeReject, timeout, 'chat_status 超时')
  }).then((res) => {
    // ok:false 的回包（session not found / C++ 拒收）转成 reject，把 msg 带进 Error.message，
    // 让前端能与「超时」/「桥不可用」区分；正常包原样透传。
    if (res && typeof res === 'object' && res.ok === false) {
      throw new Error('chat_status: ' + (res.msg || 'unknown'))
    }
    return res
  })
}
// 从事件 / 回包取最终内容 —— chatAgent 与 App 共用同一口径。
// 兼容字段：content（首选，RPC 回包）/ summary（uipc finish 事件的正文）/ text / result.content /
// data.content。
export function extractDoneContent(res) {
  if (!res || typeof res !== 'object') return ''
  if (typeof res.content === 'string' && res.content) return res.content
  if (typeof res.summary === 'string' && res.summary) return res.summary
  if (typeof res.text === 'string' && res.text) return res.text
  if (res.result && typeof res.result.content === 'string') return res.result.content
  if (res.data && typeof res.data.content === 'string') return res.data.content
  return ''
}
// ==================== 项目 / 工作区类命令 ====================
//
// 这一组命令**不属于任何会话**：它们读写的是项目注册表（工作区 / 项目行 / 会话行），
// 没有 sid 可传。但 callBridge 有非空守卫（空串直接抛），所以固定传哨兵 `__global__`
// （沿袭本仓 sessions.js 的 '__bootstrap__' 先例）。
//
// 参数怎么传：这一组每条命令都有 1~3 个具名参数（project_id / workspace_id / path / name…），
// cppBridge 只有 a/b/c 三个字符串位、且第 4 位被 reqId 占用 ⇒ 放不下。
// 统一走 **第 2 参 = JSON 字符串**：C++ 侧 project_bridge.cpp::argObj() 解析它。
// 新增命令时只改 JSON 里的键，不动信封。
//
// 🔴 返回语义：**ok:false 不 reject**。delete_workspace 这类命令的失败是**业务态**
// （'default_workspace' / 'not_empty' / 'not_found'），调用方要拿 reason 弹不同提示 ——
// 抛异常会把 reason 埋进 Error 里。只有「桥不可用 / 超时」才 reject。
export const GLOBAL_SID = '__global__'

// 原生对话框类命令（pick_folder / pick_images / pick_files）专用超时。
// 🔴 为什么不能用默认 8s：这些命令在 C++ **UI 线程里同步跑 IFileDialog::Show()**，模态循环
//    不返回，回包物理上不可能先到 —— 8s 一到 Promise 就 reject，用户**挑完目录也没人要**
//    （回调里只看见「pick_folder 超时」+ 已选路径丢弃）。
//    2026-10-17 端到端实测：在对话框里翻了 10 分钟目录，回来是「选择目录失败：pick_folder 超时」，
//    新增项目表单根本没出现；同一次流程压到 8s 内点完才成功。
//    对话框开着时 UI 本来就是模态的（点不了别处），超时在这里没有任何保护价值，只有误伤。
export const NATIVE_DIALOG_TIMEOUT_MS = 30 * 60 * 1000

export function callGlobalBridge(cmd, params = {}, timeout = 8000) {
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!bridgeAvailable()) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    if (!callBridge(cmd, JSON.stringify(params || {}), '', String(reqId), GLOBAL_SID)) {
      reject(new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）'))
      return
    }
    registerPending(GLOBAL_SID, reqId, resolve, reject, timeout, `${cmd} 超时`)
  })
}

// 由 C++ 回传的结果统一按 sessionId 先路由，再按 reqId 精确 resolve。
// C++ 端 InjectSessionId 一定会把 sessionId 注入到回包，所以即使老命令（get_status 等）
// 也带 sessionId，可以统一走这条路径。
// —— 结果通道（result）只做寻址/关联，不再派发事件 ——
// 整轮收口由事件通道的 uipc finish/idle 承担（chat_assemble.cpp 在回包之后发），
// 回包只 settle 发起时登记的 pending Promise。
// 🔴 node 侧（自检脚本 esbuild 打包后跑）没有 window ⇒ 这里只装浏览器环境；
//    浏览器里行为不变（窗口大小 0）。
if (typeof window !== 'undefined') {
  window.onCppResult = function (res) {
    let routed = false
    if (res && typeof res === 'object' && res.reqId != null && res.sessionId != null) {
      const map = pendingBySession.get(res.sessionId)
      const p = map ? map.get(String(res.reqId)) : null
      if (p) {
        map.delete(String(res.reqId))
        p.resolve(res)
        routed = true
      }
    }
    return routed
  }
}

// 取下一个请求 id。seq 是模块级 let —— ES module 的 import 绑定是只读的，
// 所以外层模块不能直接 ++seq，只能走这个函数（语义与 ++seq 完全一致）。
export function nextReqId() { return ++seq }
