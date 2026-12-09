// ProjectBrowser.jsx — 辅助区 · 工具① · 项目浏览（面板**内部再分左右区**）
// 右侧 220px = 文件树列（PBTree.jsx）；左侧剩余宽度 = 预览列（PBPreview.jsx：`.pb-vh` 文件头 + `.pb-view` 内容撑满）。
// 🔴 v1.34.4：面板窄于 PB_DRAWER_MAX_W（lib/pbLayout.js）⇒ 文件树收成「右侧抽屉」（.pb-edge 热区滑出、选中文件后自动收起，开关在 usePbDrawer.js）；dev 预览 / 没选项目 / 二进制 ⇒ 如实报缺口。

import { useCallback } from 'react'
import PBTree from './PBTree'
import PBPreview from './PBPreview'
import { useProjectBrowser } from './useProjectBrowser'
import { usePbDrawer } from './usePbDrawer'

// `.pb` 壳：左右两列的横向 flex 宿主（高度撑满辅助区）。
function PB({ children }) {
  return (
    <div className="pb">
      <div className="pb-main pb-center">{children}</div>
    </div>
  )
}

// 空态 / 错态：统一一条提示横幅（.pb-gap），不假装有内容。
function PBNotice({ status, err, hint }) {
  if (status === 'no-project') {
    return <div className="pb-gap">请先在左栏选一个项目，再使用项目浏览工具。</div>
  }
  if (status === 'no-path') {
    return (
      <div className="pb-gap">
        项目路径未注册（<code>registry.path</code> 为空）—— 没法列目录。请检查项目添加流程。
      </div>
    )
  }
  if (status === 'loading') {
    return <div className="pb-empty">正在加载项目根…</div>
  }
  return (
    <div className="pb-gap">
      列目录失败：{err?.msg}{' '}
      <code style={{ marginLeft: 4 }}>reason={err?.reason || 'unknown'}</code>
      {hint ? (
        <>
          <br />
          <span style={{ fontSize: 10.5, opacity: 0.85 }}>{hint}</span>
        </>
      ) : null}
    </div>
  )
}


// 就绪态：左预览列 + 右文件树列（窄档下文件树收成右侧抽屉）。
function PBLayout({ drawer, pb, projectId, projectPath, onToggleFile, onOpenPath }) {
  return (
  <div className={`pb${drawer.narrow ? ' pb-narrow' : ''}`} ref={drawer.hostRef}>
    <div className="pb-main">
      <PBPreview
        state={pb.state}
        projectPath={projectPath}
        onClose={pb.closeFile}
        onImgError={pb.onImgError}
      />
    </div>
    <div className={`pb-tree${drawer.open ? ' pb-drawer-open' : ''}`}>
      <PBTree
        state={pb.state}
        projectId={projectId}
        projectPath={projectPath}
        onToggleDir={pb.toggleDir}
        onToggleFile={onToggleFile}
        onOpenPath={onOpenPath}
      />
    </div>
    {/* 窄档专用：右缘热区 —— 鼠标移到这里抽屉自动滑出（宽档没有这根热区）。 */}
    {drawer.narrow ? (
      <div
        className="pb-edge"
        title="鼠标移到右缘展开文件树"
        aria-label="展开文件树"
        onMouseEnter={drawer.openDrawer}
      />
    ) : null}
  </div>
  )
}

export default function ProjectBrowser({ projectId, projectPath }) {
  const pb = useProjectBrowser(projectId, projectPath)
  const drawer = usePbDrawer()

  // 选中打开文件 ⇒ 抽屉自动收起（窄档下抽屉是浮层，盖着预览就没法看了）。
  const onToggleFile = useCallback((path, name) => {
    pb.toggleFile(path, name)
    drawer.closeDrawer()
  }, [pb.toggleFile, drawer.closeDrawer])
  const onOpenPath = useCallback((path, name) => {
    pb.openPath(path, name)
    drawer.closeDrawer()
  }, [pb.openPath, drawer.closeDrawer])

  if (pb.status !== 'ready') {
    return (
      <PB>
        <PBNotice status={pb.status} err={pb.err} hint={pb.hint} />
      </PB>
    )
  }
  return (
    <PBLayout
      drawer={drawer}
      pb={pb}
      projectId={projectId}
      projectPath={projectPath}
      onToggleFile={onToggleFile}
      onOpenPath={onOpenPath}
    />
  )
}