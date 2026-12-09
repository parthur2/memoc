// PBPreview.jsx —— 项目浏览 · 左侧预览列（`.pb-vh` 文件头 + `.pb-view` 内容）
// 四类内容各走各的渲染路径（**不共用一套**）：代码/文本（等宽 + 行号 gutter + highlight.js 高亮）、markdown（复用 zone/shared/Markdown.jsx）、图片（file:/// 直出，点击进全屏）、二进制（如实说「不支持预览」）。
// 诚实边界：图片加载失败（文件被删 / CEF 拦了 file://）**如实报错**，不显示空白框假装成功；二进制判据 = **内容**，不是扩展名。

import { useEffect, useMemo, useState } from 'react'
import Markdown from '../shared/Markdown'
import { Icon } from '../shared/icons'
import ErrorBoundary from '../../shared/ErrorBoundary'
import { PREVIEW_KIND_LABEL, absOf, fileUrl, looksBinary, previewKind } from '../../../lib/pbFiles'
import { highlightCode } from '../../../lib/codeHighlight'
import { revealPath } from '../../../lib/projects'
import { showToast } from '../../../lib/toast'
import { useZoomPan, zoomBy } from '../../../lib/zoomPan'
import PBImageTools, { rotateBy } from './PBImageTools'
import PBImageViewer from './PBImageViewer'

// 文件头：文件名 + 类型徽标 + 截断提示 + （图片时）工具条 + 关闭按钮。
function PreviewHead({ state, onClose, tools }) {
  if (!state.openFile) {
    return (
      <div className="pb-vh">
        <Icon name="folder" size={12} />
        <span className="pb-vh-name">未打开文件</span>
      </div>
    )
  }
  const kind = state.openKind || previewKind(state.openName)
  return (
    <div className="pb-vh">
      <Icon name="file" size={12} />
      <span className="pb-vh-name" title={state.openFile}>{state.openName || state.openFile}</span>
      <span className="pb-vh-kind">{PREVIEW_KIND_LABEL[kind] || kind}</span>
      {state.fileMeta && state.fileMeta.truncated ? <span className="pb-vh-warn">已截断</span> : null}
      {tools}
      <span className="pb-vh-sp" />
      <button
        className="mini"
        type="button"
        title="关闭预览"
        aria-label="关闭预览"
        onClick={onClose}
      >
        <Icon name="close" size={12} />
      </button>
    </div>
  )
}

// 代码视图：左侧行号 gutter + 右侧高亮代码（两列同字体同行高 ⇒ 行对齐）。
function CodeView({ text, lang }) {
  const lines = useMemo(() => String(text || '').split(/\r?\n/), [text])
  const html = useMemo(() => highlightCode(text, lang), [text, lang])
  if (!html) {
    // 语言未注册 ⇒ 纯文本行（不假装高亮）。
    return (
      <div className="pb-view pb-code">
        {lines.map((ln, i) => (
          <span key={i} className="ln">{(i + 1).toString().padStart(4, ' ')}  {ln}</span>
        ))}
      </div>
    )
  }
  return (
    <div className="pb-view pb-code pb-code-wrap">
      <div className="pb-gutter" aria-hidden="true">
        {lines.map((_, i) => <span key={i} className="ln">{i + 1}</span>)}
      </div>
      {/* highlight.js 的输出是**已转义**的安全 HTML（< > & 都被处理过）⇒ 可直接注入 */}
      <pre className="pb-code-body"><code className="hljs" dangerouslySetInnerHTML={{ __html: html }} /></pre>
    </div>
  )
}

// 未打开文件时的引导态。
function EmptyView() {
  return (
    <div className="pb-view pb-plain">
      <div className="pb-empty">
        在右侧文件树里点一个文件
        <br />
        代码带行号与高亮 · markdown 渲染 · 图片直接看
      </div>
    </div>
  )
}

// 读取失败 / 二进制 —— 如实说明，不假装有内容。
function NoticeView({ children }) {
  return (
    <div className="pb-view pb-plain">
      <div className="pb-gap">{children}</div>
    </div>
  )
}


// 图片加载失败 / SVG 解析失败的提示（ImageView 的错误分支）。
function ImageErrorNotice({ state }) {
  const isSvg = !!state.imgSrc || /svg/i.test(state.openName || '')
  return (
    <NoticeView>
      {isSvg ? (
        <>
          这个 SVG 打不开：{state.imgError}
          <br />
          <span style={{ fontSize: 10.5, opacity: 0.85 }}>
            SVG 按 <b>XML</b> 解析，一处非法字符就会让整份图被浏览器拒收
            （最常见：正文里的 <code>&amp;</code> 要写成 <code>&amp;amp;</code>）。
          </span>
          {state.imgErrLine ? (
            <>
              <br />
              <code style={{ fontSize: 10.5 }}>{state.imgErrLine}</code>
            </>
          ) : null}
        </>
      ) : (
        <>
          图片加载失败：{state.imgError}
          <br />
          <span style={{ fontSize: 10.5, opacity: 0.85 }}>路径：{state.openFile}</span>
        </>
      )}
    </NoticeView>
  )
}

// 图片视图（点击进全屏；按住可拖动平移；滚轮可缩放）。
function ImageView({ state, projectPath, onImgError, imgState, onOpenFull }) {
  const src = state.imgSrc || fileUrl(absOf(state.openFile, projectPath))
  const zp = useZoomPan({
    zoom: imgState.zoom, onZoom: imgState.setZoom, pan: imgState.pan, onPan: imgState.setPan,
  })
  if (state.imgError) {
    return <ImageErrorNotice state={state} />
  }
  return (
    <div
      className="pb-view pb-imgbox"
      onClick={() => { if (zp.consumeDrag()) return; onOpenFull() }}
      title="点击全屏查看"
    >
      <img
        className={zp.dragging ? 'pb-img dragging' : 'pb-img'}
        ref={zp.attachRef}
        {...zp.bind}
        src={src}
        alt={state.openName || ''}
        title="拖动平移 · 滚轮缩放 · 点击全屏"
        style={{ transform: zp.transform(`rotate(${imgState.rot}deg)`) }}
        onError={() => onImgError && onImgError('浏览器没能载入这张图片')}
      />
    </div>
  )
}

// 内容区：按 openKind 分发。
function PreviewBody({ state, projectPath, onImgError, imgState, onOpenFull }) {
  if (!state.openFile) return <EmptyView />
  if (state.fileError) {
    return (
      <NoticeView>
        读取失败：{state.fileError.msg}{' '}
        <code style={{ marginLeft: 4 }}>reason={state.fileError.reason || 'unknown'}</code>
      </NoticeView>
    )
  }
  if (state.openKind === 'image') {
    return (
      <ImageView
        state={state}
        projectPath={projectPath}
        onImgError={onImgError}
        imgState={imgState}
        onOpenFull={onOpenFull}
      />
    )
  }
  if (state.openKind === 'markdown') {
    return (
      <div className="pb-view pb-md">
        <Markdown text={state.fileText} basePath={state.openFile} />
      </div>
    )
  }
  // 文本 / 代码：先按**内容**判二进制（不是扩展名白名单）⇒ 非二进制尽量可看。
  if (looksBinary(state.fileText)) {
    return (
      <NoticeView>
        不支持预览：{state.openName} 是**二进制文件**（内容里检测到控制字符 / NUL）。
        <br />
        <span style={{ fontSize: 10.5, opacity: 0.85 }}>
          文本类文件（代码 / 配置 / 日志 / 任意纯文本）都可以直接看。
        </span>
      </NoticeView>
    )
  }
  return <CodeView text={state.fileText} lang={state.openLang} />
}

// 图片的缩放 / 旋转 / 平移 / 全屏状态：**文件头与全屏共用一份**（同一 zoom/rot/pan）；
//   换文件时复位（否则上一张的 400% 会带到下一张）。
function useImageTransform(openFile) {
  const [zoom, setZoom] = useState(1)
  const [rot, setRot] = useState(0)
  const [pan, setPan] = useState({ x: 0, y: 0 })
  const [full, setFull] = useState(false)

  useEffect(() => {
    setZoom(1)
    setRot(0)
    setPan({ x: 0, y: 0 })
    setFull(false)
  }, [openFile])

  return {
    zoom,
    rot,
    pan,
    full,
    setFull,
    setZoom,
    setPan,
    zoomIn: () => setZoom((v) => zoomBy(v, 1)),
    zoomOut: () => setZoom((v) => zoomBy(v, -1)),
    rotate: (d) => setRot((v) => rotateBy(v, d)),
    reset: () => { setZoom(1); setRot(0); setPan({ x: 0, y: 0 }) },
  }
}

// 图片时的工具条（挂在文件头那一行右侧）。
function ImageTools({ img, onReveal }) {
  return (
    <PBImageTools
      zoom={img.zoom}
      rot={img.rot}
      onZoomIn={img.zoomIn}
      onZoomOut={img.zoomOut}
      onRotate={img.rotate}
      onReset={img.reset}
      onReveal={onReveal}
    />
  )
}

export default function PBPreview({ state, projectPath, onClose, onImgError }) {
  const img = useImageTransform(state.openFile)
  const isImage = state.openKind === 'image'

  // 「在资源管理器中打开所在目录」—— 后端 reveal_path（打开目录并选中该文件）。
  const onReveal = async () => {
    if (!state.openFile) return
    try {
      await revealPath({ path: state.openFile })
    } catch (e) {
      showToast(`打开目录失败：${e?.message || e}`)
    }
  }

  const tools = isImage ? <ImageTools img={img} onReveal={onReveal} /> : null

  return (
    // 🔴 预览区错误边界：某个文件渲染炸了（坏 SVG / 超大文本 / 高亮器抛错）只降级预览列，
    //   文件树与辅助区其余页签不受影响；换文件（resetKey 变）自动恢复。
    <ErrorBoundary label="文件预览" resetKey={state.openFile}>
      <PreviewHead state={state} onClose={onClose} tools={tools} />
      <PreviewBody
        state={state}
        projectPath={projectPath}
        onImgError={onImgError}
        imgState={img}
        onOpenFull={() => img.setFull(true)}
      />
      {img.full && isImage ? (
        <PBImageViewer
          src={state.imgSrc || fileUrl(absOf(state.openFile, projectPath))}
          name={state.openName}
          zoom={img.zoom}
          rot={img.rot}
          pan={img.pan}
          onZoom={img.setZoom}
          onPan={img.setPan}
          onZoomIn={img.zoomIn}
          onZoomOut={img.zoomOut}
          onRotate={img.rotate}
          onReset={img.reset}
          onReveal={onReveal}
          onClose={() => img.setFull(false)}
        />
      ) : null}
    </ErrorBoundary>
  )
}
