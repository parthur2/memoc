// compresslab.js —— 上下文压缩：配置读写 + 压缩测试台的前端接口
// 🔴 为什么测试台是「起任务 + 轮询」两段式：桥命令跑在 CEF 的 **UI 线程**上，
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { bridgeAvailable, callGlobalBridge } from './bridge'

export const CL_CMD_READ = 'read_compress_config'
export const CL_CMD_WRITE = 'write_compress_config'
export const CL_CMD_RESTORE = 'restore_compress_config'
export const CL_CMD_TEST = 'run_compress_test'
export const CL_CMD_TEST_RESULT = 'run_compress_test_result'

const READ_TIMEOUT_MS = 5000
const WRITE_TIMEOUT_MS = 8000
const POLL_TIMEOUT_MS = 5000
const POLL_INTERVAL_MS = 600
const TEST_MAX_WAIT_MS = 180 * 1000

function ensureBridge() {
  if (!bridgeAvailable()) throw new Error('cppBridge 不可用（上下文设置需在 memoc 桌面壳内使用）')
}

function rejectIfFailed(res, cmd) {
  if (res && typeof res === 'object' && res.ok === false) {
    throw new Error(res.msg || `${cmd} 被后端拒绝`)
  }
  return res
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms))
}

/** 读 compress.yaml（可编辑的 system / prompt 两段 + 只读参数 + 当前默认模型） */
export async function readCompressConfig() {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge(CL_CMD_READ, {}, READ_TIMEOUT_MS), CL_CMD_READ)
}

/** 写 compress.yaml 的 system / prompt 两段（后端改完即重载注册表 ⇒ 立刻对压缩生效） */
export async function writeCompressConfig(system, prompt) {
  ensureBridge()
  return rejectIfFailed(
    await callGlobalBridge(CL_CMD_WRITE, { system, prompt }, WRITE_TIMEOUT_MS),
    CL_CMD_WRITE,
  )
}

/** 恢复出厂版本（后端 = 首次写入前的 .bak 快照）；没有快照时后端会报错，如实透出 */
export async function restoreCompressConfig() {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge(CL_CMD_RESTORE, {}, WRITE_TIMEOUT_MS), CL_CMD_RESTORE)
}

/** 起一次压缩测试（后台线程跑 LLM）→ 返回 job_id
 *  mid: 模型行主键（models.mid，整数）；<= 0 / 不传 ⇒ 后端用全局默认模型。
 *  🔴 模型用 mid 不用模型名（名字可跨供应商重名，不是标识）。
 */
export async function startCompressTest(context, demand, mid = 0) {
  ensureBridge()
  return rejectIfFailed(
    await callGlobalBridge(CL_CMD_TEST, { context, demand, mid: Number(mid) || 0 }, READ_TIMEOUT_MS),
    CL_CMD_TEST,
  )
}

/**
 * 轮询到任务结束，返回结果对象（含 system / user / summary / think / 占比 / 用量 / 耗时）；
 * opts: { intervalMs, maxWaitMs } —— 供自检脚本缩短间隔。
 * 🔴 回包里的 `err` 是**软诊断**（调用成功但摘要不可用）：后端照样 ok=true 回结果 + err 有值 ⇒ 这里**不抛**，由界面显示成红条。
 */
export async function waitCompressTest(jobId, opts = {}) {  const interval = opts.intervalMs ?? POLL_INTERVAL_MS
  const maxWait = opts.maxWaitMs ?? TEST_MAX_WAIT_MS
  const t0 = Date.now()
  for (;;) {
    const res = rejectIfFailed(
      await callGlobalBridge(CL_CMD_TEST_RESULT, { job_id: jobId }, POLL_TIMEOUT_MS),
      CL_CMD_TEST_RESULT,
    )
    if (res && res.done) return res
    if (Date.now() - t0 > maxWait) throw new Error('压缩测试超时（内部模型一直没回）')
    await sleep(interval)
  }
}

/** 一步到位：起任务 + 轮询到结果（测试台「开始压缩」按钮用）
 *  mid: 模型行主键（models.mid）；<= 0 / 不传 ⇒ 用全局默认模型。
 */
export async function runCompressTest(context, demand, mid = 0, opts = {}) {
  const started = await startCompressTest(context, demand, mid)
  return waitCompressTest(started.job_id, opts)
}
