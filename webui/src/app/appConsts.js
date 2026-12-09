// webui/src/app/appConsts.js —— App 的模块级常量（响应式断点 / 草稿伪 sid）。
//   <900px 收 Z-Aux 辅助区；<600px 收 Z0 Rail。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const COMPACT_MQ = '(max-width: 899px)'   // <900 收 Z-Aux
export const RAIL_MQ = '(max-width: 599px)'      // <600 收 Z0 Rail（React 不渲染）

// 草稿会话的伪 sid（Rail 顶部「新建任务」→ 未绑定项目的本地内存会话；
// 用户在 Composer 选好项目、发送第一条消息时才 create_session_in_project 落库换真 cid）。
// 不落库、不建后端通道 —— 关掉前没有库行，唯一痕迹是 sessions store 里一条空会话。
export const DRAFT_SID = '__draft__'
