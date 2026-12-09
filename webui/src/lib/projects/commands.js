// projects/commands.js —— 命令封装**桶文件**：各主题实现分列于 projects/commands*.js。
// 桶只做 re-export ⇒ 调用方（lib/projects.js / lib/drafts.js / 组件）零改动。
// 数据契约见 ../projects.js 文件头；命令名表见 ./tables.js。

export * from './commandsWorkspace'
export * from './commandsSession'
export * from './commandsFiles'
export * from './commandsDialogs'
export * from './commandsSystem'
