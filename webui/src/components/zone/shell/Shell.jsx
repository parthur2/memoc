// Shell.jsx — 11 带的装配点（Z-app + Z0–Z7）
// 层级（与设计稿 DOM 逐一对应）：.z-shell > [Z-app AppBar 44px / .z-body > [Z0 Rail 268px、.main > [.col、.splitter 5px、.aux（默认 560，钳位 360..主区70%）、Z7 IconTrack 45px] / Z6 KeyHint 24px（底部全宽）]。
// 键位只注册**真的实现**的几个（Esc 中断本轮 / Ctrl+N 新会话 / Ctrl+B 显示隐藏 Z0 / Ctrl+1–2 切页 / Ctrl+K 命令面板）；home（HomeView）冷启动且**无项目**时替换「Z1+Z2+Z3/Z4/Z5」那一摞，Z0 Rail 仍在左侧。
import { useEffect } from 'react'
import AppBar from './AppBar'
import StatusBar from '../col/StatusBar'
import TabBar from '../col/TabBar'
import IconTrack from './IconTrack'
import TraceBar from '../col/TraceBar'
import Composer from '../col/Composer'
import KeyHint from './KeyHint'
import ChatPage from '../pages/ChatPage'
import LogPage from '../pages/LogPage'
import AuxPane from '../aside/AuxPane'   // 辅助区（工具栏 + 三个工具页签 + 中缝拖动')

// 🔴 2026-10-23（用户要求）：Z2 只剩「对话 / 日志」两页 ⇒ 快捷键也只剩 Ctrl+1 / Ctrl+2。
const PAGE_KEYS = ['chat', 'log']

function useKeys({ busy, onStop, onNewChat, onToggleRail, onPage, onCommandPalette }) {
  useEffect(() => {
    function onKey(e) {
      const k = e.key
      if (k === 'Escape') {
        if (busy) { e.preventDefault(); onStop() }
        return
      }
      if (!(e.ctrlKey || e.metaKey)) return
      const low = k.toLowerCase()
      if (low === 'n') { e.preventDefault(); onNewChat() }
      else if (low === 'b') { e.preventDefault(); onToggleRail() }
      else if (low === 'k') { e.preventDefault(); onCommandPalette && onCommandPalette() }
      else if (k >= '1' && k <= '2') { e.preventDefault(); onPage(PAGE_KEYS[Number(k) - 1]) }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [busy, onStop, onNewChat, onToggleRail, onPage, onCommandPalette])
}

// 会话列（Z1/Z2/ae-body/Z4/Z5）；home 非空时整摞被 HomeView 顶替。
function ShellCol(props) {
  const { status, tabs, conv, logs, trace, composer, home } = props
  return (
          <div className="col">
            {home ? home : (
              <>
                <StatusBar {...status} />
                <TabBar {...tabs} />
                <div className="ae-body">
                  {/* ChatPage 只渲染 .conv（实际宽度由 .col 拉伸 + 中缝决定，稿子里 col 是 flex:1）；
                     工具调用 / 警告错误在 <AuxPane>，由工具栏页签切。 */}
                  <ChatPage on={tabs.page === 'chat'} conv={conv} />
                  <LogPage
                    on={tabs.page === 'log'}
                    logs={logs.items}
                    tree={logs.tree}
                    projectId={logs.projectId}
                    conversationId={logs.conversationId}
                    activeRound={logs.activeRound}
                    onRound={logs.onRound}
                    filter={logs.filter}
                    onFilter={logs.onFilter}
                    logDir={logs.logDir}
                  />
                </div>
                <TraceBar {...trace} />
                <Composer {...composer} />
              </>
            )}
          </div>
  )
}

// 主区（.col + 中缝 + 辅助区）。
function ShellMain(props) {
  const { status, tabs, conv, logs, trace, composer, aux, home } = props
  return (
    <div className="main">
      <ShellCol
        status={status}
        tabs={tabs}
        conv={conv}
        logs={logs}
        trace={trace}
        composer={composer}
        home={home}
      />
          {/* 中缝可拖（指针事件在 AuxPane 内部挂，DOM 上只放静态元素）。
              辅助区显隐唯一开关 = aux.open（藏 = 不挂载，不靠 display:none）。 */}
          {aux && aux.open !== false ? (
            <>
              <div className="splitter" data-splitter role="separator" aria-orientation="vertical"
                   aria-label="拖动调整辅助区宽度" title="左右拖动改辅助区宽度 · 双击复位 560px"></div>
              <AuxPane {...aux} />
            </>
          ) : null}
    </div>
  )
}
export default function Shell({
  theme, layout,
  app, rail, status, tabs, conv, trace, composer, hint, track, logs,
  // 辅助区入参（项目浏览依赖 projectId + 项目根路径）
  aux,           // { tool, width, onWidthChange, open, onOpenChange, feed, alerts, logDir, projectId, projectPath, reveal }
  home,          // 冷启动首页（HomeView）—— 非空时替换 Z1/Z2/Z3/Z4/Z5 那一摞
  children,
}) {
  useKeys({
    busy: status.busy,
    onStop: status.onStop,
    onNewChat: composer.onNewChat,
    onToggleRail: app.onToggleRail,
    onPage: tabs.onPage,
    onCommandPalette: app.onCommandPalette,
  })
  return (
    <div className="z-shell" data-theme={theme} data-layout={layout}>
      <AppBar {...app} />
      <div className="z-body">
        {rail}
        <ShellMain
          status={status}
          tabs={tabs}
          conv={conv}
          logs={logs}
          trace={trace}
          composer={composer}
          aux={aux}
          home={home}
        />
        {/* IconTrack 与 aside / main 三者同级；永不隐藏 —— compact 档也保留。 */}
        <IconTrack {...track} />
      </div>
      <KeyHint {...hint} />
      {/* 一句话提示已取消显示（2026-11-04）：提示文案全部落 registry.db.toast_log，
          查看入口 = agent_cli --toast-log ⇒ 这里不再挂 <Toast/>。 */}
      {children}
    </div>
  )
}