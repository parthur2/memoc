// AuxPane.jsx — 辅助区（34px 工具栏：页签条 + 内容区）
// 页签条**只画已打开的页签**（默认只有「任务步骤」，其余从 Z7 轨道启动器点开，见 lib/auxTools.js）；
// 五个工具页面互不耦合；中缝拖动改 .aux 的 width（App.jsx 的 auxWidth 控，双击复位 560px）。

import ProjectBrowser from './ProjectBrowser'
import ToolFeed from './ToolFeed'
import AlertLog from './AlertLog'
import StepFeed from './StepFeed'
import DownloadPanel from './DownloadPanel'
import WebBrowser from './WebBrowser'
import FileView from './FileView'
import AuxBar from './AuxBar'
import { useAuxWidth } from './useAuxWidth'

// 内容区：五个工具页面各读各的数据源（feed/alerts = 工具调用与警告、diffs = 逐行 diff、
// tasksteps = 任务步骤（messagelist.tasksteps）、download* = 下载页（记录列表 + 徽标 + 回写句柄））。
function AuxBody(props) {
  const { tool, projectId, projectPath, onRevealProject, feed, alerts, logDir } = props
  const { diffs, tasksteps, agentName, downloadItems, onDownloadItems } = props
  if (tool === 'browser') {
    return (
      <ProjectBrowser
        projectId={projectId}
        projectPath={projectPath}
        onRevealProject={onRevealProject}
      />
    )
  }
  if (tool === 'steps') return <StepFeed tasksteps={tasksteps} agentName={agentName} />
  if (tool === 'feed') return <ToolFeed feed={feed || []} count={(feed && feed.length) || 0} diffs={diffs} />
  if (tool === 'alert') return <AlertLog alerts={alerts || []} count={(alerts && alerts.length) || 0} logDir={logDir} />
  if (tool === 'download') return <DownloadPanel items={downloadItems} onItems={onDownloadItems} />
  if (tool === 'web') {
    return (
      <WebBrowser
        projectPath={props.projectPath}
        webTabs={props.webTabs}
        setWebTabs={props.setWebTabs}
        webActive={props.webActive}
        setWebActive={props.setWebActive}
        webReq={props.webReq}
        setWebReq={props.setWebReq}
      />
    )
  }
  if (tool === 'fileview') {
    return (
      <FileView
        fileTabs={props.fileTabs}
        setFileTabs={props.setFileTabs}
        fileActive={props.fileActive}
        setFileActive={props.setFileActive}
      />
    )
  }
  return null
}

export default function AuxPane(props) {
  const { tool, onToolChange, tabs, onTabClose, width, onWidthChange, feed, alerts } = props
  const { projectId, onRevealProject, downloadActive } = props
  const { rootRef } = useAuxWidth({ width, onWidthChange })

  return (
    <aside className="aux" ref={rootRef} aria-label="Z-Aux 辅助区">
      <AuxBar
        tool={tool}
        onToolChange={onToolChange}
        tabs={tabs}
        onTabClose={onTabClose}
        projectId={projectId}
        onRevealProject={onRevealProject}
        feed={feed}
        alerts={alerts}
        downloadActive={downloadActive}
      />
      <div className="aux-body">
        <AuxBody {...props} />
      </div>
    </aside>
  )
}
