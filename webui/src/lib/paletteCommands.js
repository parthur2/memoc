// paletteCommands.js — Z-app 命令面板（Ctrl+K / AppBar 按钮）的命令表
// ⚠ 有意不列设计稿 §5.7 的「切项目 / 切会话 / 立即清扫 / 重启会话 / 导出对话」——
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export function buildPaletteCommands({
  setPage,
  handleNewChat,
  theme,
  setTheme,
  railOpen,
  setRailOpen,
  setProcOpen,
  setSettingsOpen,
  setTrashOpen,
}) {
  return [
    { id: 'page-chat', label: '切到 对话页', icon: 'msg', keys: 'Ctrl+1', run: () => setPage('chat') },
    { id: 'page-log', label: '切到 日志页', icon: 'file', keys: 'Ctrl+2', run: () => setPage('log') },
    { id: 'new-chat', label: '新建会话', icon: 'plus', keys: 'Ctrl+N', run: handleNewChat },
    {
      id: 'toggle-theme',
      label: `切换配色（当前：${theme === 'dark' ? '深色' : '浅色'}）`,
      icon: 'sun',
      run: () => setTheme((t) => (t === 'dark' ? 'light' : 'dark')),
    },
    { id: 'toggle-rail', label: `${railOpen ? '折叠' : '展开'} Rail`, icon: 'panel', keys: 'Ctrl+B', run: () => setRailOpen((v) => !v) },
    { id: 'open-procs', label: '打开进程树', icon: 'terminal', run: () => setProcOpen(true) },
    { id: 'open-settings', label: '打开设置', icon: 'settings', run: () => setSettingsOpen(true) },
    // 回收站（TrashView）：视图本身按设计建好，但后端无回收站命令 ⇒ 打开后如实显示缺口。
    { id: 'open-trash', label: '打开回收站（后端未实现）', icon: 'trash', run: () => setTrashOpen && setTrashOpen(true) },
  ]
}
