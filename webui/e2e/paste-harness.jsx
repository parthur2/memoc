// paste-harness.jsx —— Composer 粘贴板链路的测试承载页（真组件 + 假桥）。
// 测的是前端这一段：ctrl+v ⇒ 图片走后端上传成文件、文本进 tab 标签、tab 可 × 掉、发送时拼 <filelist> 标签。
import React from 'react'
import { createRoot } from 'react-dom/client'
import Composer from '../src/components/zone/col/Composer'
import '../src/styles/zone.scss'

// ---- mock cppBridge：记录 IPC + 按脚本回包（save_upfile 回一个假路径）----
window.__ipcCalls = []
window.__savedFiles = []
window.cppBridge = function (cmd, a, b, c, sessionId) {
  window.__ipcCalls.push({ cmd, params: a, reqId: c, sessionId })
  const reqId = c
  const sid = sessionId
  setTimeout(() => {
    try {
      let params = {}
      try { params = JSON.parse(a) } catch (_) { params = {} }
      let payload = { ok: true }
      if (cmd === 'save_upfile') {
        const path = `D:/fake/upfiles/${params.name || 'paste.png'}`
        window.__savedFiles.push(path)
        payload = { ok: true, path, name: params.name || 'paste.png', size: 1234 }
      }
      if (window.onCppResult) window.onCppResult({ ...payload, reqId, sessionId: sid })
    } catch (_) { /* ignore */ }
  }, 0)
  return true
}

function Harness() {
  const [value, setValue] = React.useState('')
  const [attachments, setAttachments] = React.useState([])
  const [images, setImages] = React.useState([])
  const [pastes, setPastes] = React.useState([])
  return (
    <Composer
      value={value}
      onChange={setValue}
      onSend={(text, imgs) => { window.__sent = { text, imgs } }}
      onStop={() => {}}
      busy={false}
      disabled={false}
      attachments={attachments}
      onAttachmentsChange={setAttachments}
      images={images}
      onImagesChange={setImages}
      pastes={pastes}
      onPastesChange={setPastes}
    />
  )
}

createRoot(document.getElementById('root')).render(<Harness />)
