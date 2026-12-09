// uiconfig.js — 桌面端配置的前端读写接口（设计稿 §5.5 的持久化后端）
// 🔴 storage.root 是自举键（决定 registry.db 在哪），不能住在它自己打开的库里 ——
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
import { bridgeAvailable, callGlobalBridge } from './bridge'

// 命令名（与后端 project_bridge.cpp 逐字一致）。
export const CFG_CMD_READ = 'read_ui_config'
export const CFG_CMD_WRITE = 'write_ui_config'

// 2s：真实命令会回包；桥不可用（dev 预览）时才走到超时/不可用分支。
const CFG_TIMEOUT_MS = 2000

// 设计稿 §5.5 的默认值 —— **以 src/storage/config_defaults.h 的 ui.* 段真值为准**（5 个日志开关默认 false）。
export const UI_CONFIG_DEFAULTS = {
  'ui.layout': 'studio',
  'ui.z3_split': 60,
  'ui.rail_width': 260,
  'ui.theme': 'dark',
  // 窗口圆角：round = 系统 8px（Win11 DWM 裁剪）/ square = 直角。
  'ui.window_corner': 'round',
  // 界面语言（zh / en）：中文 ⇒ 版本与下载源走国内镜像；英文 ⇒ GitHub 原址。
  'ui.language': 'zh',
  'ui.history_page_size': 5,
  // 文档/代码查看区的统一字号（px；下限 13.5，见 lib/viewerFont.js）。
  'ui.viewer_font_px': '13.5',
  // 左栏项目组展开/收缩记忆（JSON 字符串；空串 = 没有记忆 ⇒ 走默认规则）。
  // 见 lib/railExpand.js（落点理由：base_config 的 ui 段 = 本机 UI 偏好）。
  'ui.rail_expanded': '',
  'logs.trace': false,
  'logs.tool': false,
  'logs.request': false,
  'logs.response': false,
  'logs.content': true,
  'logs.msg': false,
  'logs.loop': true,
  'logs.warn': true,
  'retention.session_days': 0,
  'retention.log_days': 30,
  'retention.orphan_log_days': 7,
  'session.max_running': 4,
  'events.prefer': 'auto',
  'events.fallback_ms': 3000,
}

// 读配置：→ { ok:true, values:{...} }。桥不可用 ⇒ reject（调用方展示错误，不静默）。
export async function readUiConfig() {
  if (!bridgeAvailable()) throw new Error('cppBridge 不可用（本机文件配置需在 memoc 桌面壳内读写）')
  const res = await callGlobalBridge(CFG_CMD_READ, {}, CFG_TIMEOUT_MS)
  if (res && typeof res === 'object' && res.ok === false) {
    throw new Error(res.msg || 'read_ui_config 被后端拒绝')
  }
  return res
}

// 写配置：values = { 'ui.layout': 'focus', ... } 的**部分键**（只发改动项；后端做「读原文本 →
// 只替换值」以保留注释）。→ { ok, applied, not_found, values }。失败 ⇒ reject（调用方必须提示）。
export async function writeUiConfig(values) {
  if (!bridgeAvailable()) throw new Error('cppBridge 不可用（本机文件配置需在 memoc 桌面壳内读写）')
  const res = await callGlobalBridge(CFG_CMD_WRITE, { values: values || {} }, CFG_TIMEOUT_MS)
  if (res && typeof res === 'object' && res.ok === false) {
    throw new Error(res.msg || 'write_ui_config 被后端拒绝')
  }
  return res
}

