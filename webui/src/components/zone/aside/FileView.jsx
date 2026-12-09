// FileView.jsx —— aux「文件查看」页签：子 tab 工具行 + 当前文件的内容（markdown 渲染 / 文本 / 图片）。
// 🔴 markdown 文档里的**文件链接**默认落到这里；一个文件一个子 tab，最多 10 个（超了淘汰最早的）。
import { useCallback } from 'react'
import Markdown from '../shared/Markdown'
import FileTabStrip from './FileTabStrip'
import { useFileView } from './useFileView'
import { closeFileTab } from '../../../lib/fileTabs'
import { fileUrl, looksBinary } from '../../../lib/pbFiles'

// 内容区：按文件类型各走各的渲染路径（markdown / 文本 / 图片 / 不支持）。
function FileBody({ tab, view }) {
  if (!tab) {
    return (
      <div className="fv-note">
        在 markdown 文档里点**文件链接**就会在这里打开（一个文件一个页签，最多 10 个）。
      </div>
    )
  }
  if (view.error) {
    return (
      <div className="fv-note">
        读取失败：{view.error}
      </div>
    )
  }
  if (view.loading) return <div className="fv-note">读取中…</div>
  if (view.kind === 'image') {
    return (
      <div className="fv-view fv-img">
        <img src={fileUrl(tab.path)} alt={tab.name || tab.path} />
      </div>
    )
  }
  if (view.kind === 'markdown') {
    // basePath = 本文件路径 ⇒ 文档里的相对链接按它所在目录解析。
    return (
      <div className="fv-view fv-md">
        <Markdown text={view.text} basePath={tab.path} />
      </div>
    )
  }
  if (looksBinary(view.text)) {
    return <div className="fv-note">不支持预览：{tab.name} 是**二进制文件**。</div>
  }
  return (
    <div className="fv-view fv-text">
      <pre>{view.text}</pre>
    </div>
  )
}

// 文件查看页签本体：子 tab 工具行 + 内容区。
export default function FileView(props) {
  const { fileTabs, setFileTabs, fileActive, setFileActive } = props
  const tab = fileTabs.find((t) => Number(t.id) === Number(fileActive)) || null
  const view = useFileView(tab)

  const onClose = useCallback((id) => {
    const next = closeFileTab(fileTabs, fileActive, id)
    setFileTabs(next.tabs)
    setFileActive(next.active)
  }, [fileTabs, fileActive, setFileTabs, setFileActive])

  return (
    <div className="aux-fv">
      <FileTabStrip
        tabs={fileTabs}
        activeId={fileActive}
        onSwitch={setFileActive}
        onClose={onClose}
      />
      <FileBody tab={tab} view={view} />
    </div>
  )
}
