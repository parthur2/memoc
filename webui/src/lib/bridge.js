// webui/src/lib/bridge.js —— bridge 门面：把 core / chat 两层再导出给全前端。
// 外部一律 `from './lib/bridge'` 导入；分层只为内部组织（单文件 30KB 红线）。
export * from './bridge_core'
export * from './bridge_chat'
export * from './bridge_queue'
export * from './wsTransport'

