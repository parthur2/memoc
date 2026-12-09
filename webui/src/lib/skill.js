// skill.js —— 技能域桥命令封装（已装列表 / 卸载 / 搜索 / 安装）。
// 命令名与 C++ 侧逐字一致（src/midware/project/project_bridge_skill.cpp）。
import { bridgeAvailable, callGlobalBridge } from './bridge'

const SKILL_TIMEOUT_MS = 8000
// 搜索 / 安装由后端调官方 skillhub CLI（要走网络）⇒ 超时放宽。
const SKILL_CLI_TIMEOUT_MS = 120000

function ensureBridge() {
  if (!bridgeAvailable()) throw new Error('cppBridge 不可用（请在 memoc 桌面壳内运行）')
}

function rejectIfFailed(res, cmd) {
  if (res && typeof res === 'object' && res.ok === false) {
    throw new Error(res.msg || `${cmd} 被后端拒绝`)
  }
  return res
}

/** 已装技能列表 + skillhub CLI 可用性。 */
export async function skList() {
  ensureBridge()
  return rejectIfFailed(await callGlobalBridge('skill_list', {}, SKILL_TIMEOUT_MS), 'skill_list')
}

/** 卸载一个技能（连目录一起删）。 */
export async function skRemove(name) {
  ensureBridge()
  return rejectIfFailed(
    await callGlobalBridge('skill_remove', { name: String(name || '') }, SKILL_TIMEOUT_MS),
    'skill_remove',
  )
}

/** 调官方 skillhub 搜索：回结构化结果（results）+ 原始文本（output，解析不出结构时兜底展示）。 */
export async function skSearch(query) {
  ensureBridge()
  return rejectIfFailed(
    await callGlobalBridge('skill_search', { query: String(query || '') }, SKILL_CLI_TIMEOUT_MS),
    'skill_search',
  )
}

/** 调官方 skillhub 装技能（装进 memoc 的技能目录）。 */
export async function skInstall(slug) {
  ensureBridge()
  return rejectIfFailed(
    await callGlobalBridge('skill_install', { slug: String(slug || '') }, SKILL_CLI_TIMEOUT_MS),
    'skill_install',
  )
}
