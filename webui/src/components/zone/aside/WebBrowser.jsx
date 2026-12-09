// WebBrowser.jsx —— 辅助区「内置浏览器」页签：网址页签条 + 地址栏 + 工具条 + 页面视图。
// 🔴 tool key = 'web'（'browser' 已被「项目浏览」占用）；状态在 useWebBrowser.js，纯逻辑在 lib/webBrowser.js。
// 两种模式：真壳里走 CEF 原生 browser，无桥时退回 iframe；网页里的链接一律留在程序内（后端接管弹窗 ⇒ 新开 tab）。
import { useCallback, useRef, useState } from 'react'
import { Icon } from '../shared/icons'
import { nativeAvailable } from '../../../lib/webBrowserBridge'
import {
  useFallbackTabs, useLocalDir, useLocalPicker, useNativeWebControl,
  useNativeWebSlot, useStaticServer, useWebEvents, useWebOpenReq, useWebPanelState, useWebTabOps,
} from './useWebBrowser'
import WebTabStrip from './WebTabStrip'

// 工具条上的一颗按钮（图标 + 无障碍标签）。
function ToolBtn({ icon, title, disabled, onClick }) {
  return (
    <button className="wb-btn" type="button" title={title} aria-label={title} disabled={disabled} onClick={onClick}>
      <Icon name={icon} size={13} />
    </button>
  )
}

// 本地目录视图：子目录可进入，网页文件点开即浏览。
function DirList({ dir, entries, onEnter, onOpen }) {
  const dirs = entries.filter((e) => e.d)
  const pages = entries.filter((e) => !e.d && /\.(html?|HTML?)$/.test(String(e.n || '')))
  if (!dirs.length && !pages.length) {
    return <div className="wb-note">该目录里没有子目录，也没有 html 文件</div>
  }
  return (
    <div className="wb-dir">
      <div className="wb-dir-path" title={dir}>{dir}</div>
      {dirs.map((e) => (
        <button key={e.n} className="wb-dir-row" type="button" onClick={() => onEnter(dir, e.n)}>
          <Icon name="folder" size={13} />
          <span className="wb-dir-name">{e.n}</span>
        </button>
      ))}
      {pages.map((e) => (
        <button key={e.n} className="wb-dir-row" type="button" onClick={() => onOpen(dir, e.n)}>
          <Icon name="file" size={13} />
          <span className="wb-dir-name">{e.n}</span>
        </button>
      ))}
    </div>
  )
}

// 地址栏 + 工具条。
function WebToolbar(props) {
  const { value, onChange, onGo, back, forward, reload, canBack, canForward, onPickFile, onPickDir } = props
  return (
    <div className="wb-bar">
      <ToolBtn icon="back" title="后退" disabled={!canBack} onClick={back} />
      <ToolBtn icon="forward" title="前进" disabled={!canForward} onClick={forward} />
      <ToolBtn icon="refresh" title="刷新" onClick={reload} />
      <ToolBtn icon="file" title="打开本地网页文件" onClick={onPickFile} />
      <ToolBtn icon="folder" title="打开本地目录" onClick={onPickDir} />
      <input
        className="wb-addr"
        value={value}
        placeholder="输入网址或本地路径（回车打开）"
        aria-label="地址栏"
        onChange={(e) => onChange(e.target.value)}
        onKeyDown={(e) => { if (e.key === 'Enter') onGo() }}
      />
      <button className="wb-go" type="button" onClick={onGo}>转到</button>
    </div>
  )
}

// 内容区：原生模式 = 占位 div（CEF 的第二个 browser 覆盖在其上）；降级模式 = 目录 / iframe / 空态。
function WebContent(props) {
  const { native, slotRef, fb, tab, dir, entries, onEnter, onOpen } = props
  if (native) return <div className="wb-slot" ref={slotRef} />
  if (dir) return <DirList dir={dir} entries={entries} onEnter={onEnter} onOpen={onOpen} />
  if (!tab || !tab.url) return <div className="wb-note">输入网址回车，或用工具条打开本地网页文件 / 目录</div>
  return (
    <iframe key={`${tab.id}-${fb.nonce}`} className="wb-frame" src={tab.url} title="内置浏览器"
      sandbox="allow-scripts allow-forms allow-modals allow-downloads" />
  )
}

// 页签本体下半部分：地址栏工具条 + 内容区（原生占位 / 目录 / iframe）。
function WebPanel(props) {
  const { panel, setDraft, content, onPickFile, onPickDir } = props
  return (
    <>
      <WebToolbar
        value={panel.shown}
        onChange={setDraft}
        onGo={panel.onGo}
        back={panel.back}
        forward={panel.forward}
        reload={panel.reload}
        canBack={panel.canBack}
        canForward={panel.canFwd}
        onPickFile={onPickFile}
        onPickDir={onPickDir}
      />
      <WebContent {...content} />
    </>
  )
}

// 内置浏览器页签本体：状态编排 + 组装（子 hook 承担 tab 运算 / 目录 / 文件选择 / 原生通道）。
export default function WebBrowser(props) {
  const { projectPath, webTabs, setWebTabs, webActive, setWebActive } = props
  const { webReq, setWebReq } = props
  const native = nativeAvailable()
  const slotRef = useRef(null)
  const [draft, setDraft] = useState('')

  const onEvent = useWebEvents(setWebTabs, setWebActive)
  const { reportRect } = useNativeWebSlot(slotRef, onEvent, native)
  const nativeCtl = useNativeWebControl(reportRect)
  const { ensure: ensureStatic } = useStaticServer()
  const ops = useWebTabOps({
    native, nativeCtl, projectPath, ensureStatic,
    tabs: webTabs, setTabs: setWebTabs, activeId: webActive, setActiveId: setWebActive,
  })
  // markdown 里的链接要点开内置浏览器 ⇒ 消费这条外部请求。
  useWebOpenReq(webReq, ops.openUrl, useCallback(() => setWebReq(null), [setWebReq]))
  const fb = useFallbackTabs(webTabs, webActive, setWebTabs)
  const { dir, entries, loadDir, enterDir, pageOf } = useLocalDir()
  const tab = webTabs.find((t) => Number(t.id) === Number(webActive)) || null
  const panel = useWebPanelState({
    native, nativeCtl, ops, fb, tab, activeId: webActive, draft, setDraft,
  })
  const { openLocalFile, openLocalDir } = useLocalPicker(
    (p) => ops.openUrl(webActive, p), loadDir,
  )

  return (
    <div className="aux-web">
      <WebTabStrip
        tabs={webTabs}
        activeId={webActive}
        onSwitch={ops.switchTab}
        onClose={(id) => ops.closeTabs([id])}
        onBulkClose={ops.closeTabs}
        onNew={ops.newTab}
      />
      <WebPanel
        panel={panel}
        setDraft={setDraft}
        content={{
          native, slotRef, fb, tab, dir, entries, onEnter: enterDir,
          onOpen: (b, n) => ops.openUrl(webActive, pageOf(b, n)),
        }}
        onPickFile={openLocalFile}
        onPickDir={openLocalDir}
      />
    </div>
  )
}
