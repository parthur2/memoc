// webui/src/lib/useAttachPicker.js —— Composer 的附件 / 图片选取 hook（拖入 / 上传 / 去重 / 封顶 / 原生对话框）。
// 从 components/zone/col/Composer.jsx 拆出（单文件 30KB 红线）；附件与图片本身是受控 props（App 按会话持有）。

import { useRef, useState } from 'react'
import { showToast } from './toast'
import { pickImages } from './projects'
import { MAX_ATTACH, MAX_IMAGES } from './attachBlocks'
import { saveUploadedFile } from './uploadFiles'

// 附件侧的共享状态：忙标志 / 隐藏文件输入框 / 附件自增 id（三处都要用 ⇒ 提到最外层）。
function useAttachState() {
  const [attBusy, setAttBusy] = useState(false)
  const fileInputRef = useRef(null)
  // 附件自增 id：React key 要唯一，而 File 对象没有稳定标识（同名文件还会重名）。
  const attSeqRef = useRef(0)
  return { attBusy, attSeqRef, fileInputRef, setAttBusy }
}

// 把一个 File 交给后端存成文件（落 memoc/tmp/upfiles）⇒ 回绝对路径。
// 没有路径附件就没法被后端读到 ⇒ 拖入的文件必须先过这一关。
async function uploadOne(file) {
  const res = await saveUploadedFile(file)
  return { name: res.name || file.name || 'file', path: res.path, size: Number(res.size) || file.size || 0 }
}

// 选文件 / 拖文件的**唯一入口**（input onChange 和 cbox onDrop 都汇到这里），保证去重、
// 封顶、toast 三件事只有一份实现 —— 两条入口各写一遍必然走样。
function useAttachFiles(props, state) {
  const { attachments, onAttachmentsChange } = props
  const { attSeqRef } = state

  async function addFiles(fileList) {
    const list = Array.from(fileList || [])
    if (!list.length) return
    // 去重键取 `path || name`：有真路径时同路径必是同一文件；拖入的文件上传前还没有路径，
    // 先按名去重（同名不同内容的两个文件会被误判成重复 —— 宁可漏加也不重复拼块）。
    const seen = new Set(attachments.map((a) => a.path || a.name))
    const room = Math.max(0, MAX_ATTACH - attachments.length)
    const picked = []
    let dup = 0
    for (const f of list) {
      const key = f.path || f.name
      if (seen.has(key)) { dup += 1; continue }
      seen.add(key)
      picked.push(f)
    }
    const accepted = picked.slice(0, room)
    const overflow = Math.max(0, picked.length - room)
    if (!accepted.length) {
      if (overflow > 0) showToast(`附件最多 ${MAX_ATTACH} 个，已忽略超出的 ${overflow} 个`)
      return
    }
    const uploaded = []
    for (const f of accepted) {
      try {
        uploaded.push(await uploadOne(f))
      } catch (e) {
        showToast(`附件上传失败：${f.name}：${String((e && e.message) || e)}`)
      }
    }
    const items = uploaded.map((u) => ({ id: `att-${attSeqRef.current++}`, ...u }))
    if (items.length) onAttachmentsChange([...attachments, ...items])
    if (overflow > 0) showToast(`附件最多 ${MAX_ATTACH} 个，已忽略超出的 ${overflow} 个`)
    else if (dup > 0) showToast(`已跳过重复附件 ${dup} 个`)
  }

  function removeAttach(id) {
    onAttachmentsChange(attachments.filter((a) => a.id !== id))
  }

  return { addFiles, removeAttach }
}

function useAttachPick(props, state) {
  const { attachments, onAttachmentsChange, onPickFiles } = props
  const { attSeqRef, fileInputRef } = state

  // 附件 chip → 原生文件多选对话框（pick_files）。拿**绝对路径**是附件能存进会话草稿的前提
  // （见文件头「原版 CEF 的 File 没有 .path」）。无壳 / 通道失败 ⇒ 退回隐藏的 <input type=file>：
  // 那条路没有路径、草稿只能记住文件名，但至少当下能用（不是「点了没反应」）。
  async function pickAttachNow() {
    if (!onPickFiles) { if (fileInputRef.current) fileInputRef.current.click(); return }
    try {
      const res = await onPickFiles()
      const list = Array.isArray(res?.files) ? res.files : []
      // 用户取消：静默收场（不是错误）
      if (!list.length) return
      const room = Math.max(0, MAX_ATTACH - attachments.length)
      const overflow = Math.max(0, list.length - room)
      const accepted = list.slice(0, room).map((f) => ({
        id: `att-${attSeqRef.current++}`,
        name: f.name || (f.path || '').split(/[\\/]/).pop() || '',
        path: f.path || '',
        size: Number(f.size) || 0,
      }))
      if (accepted.length) onAttachmentsChange([...attachments, ...accepted])
      if (overflow > 0) showToast(`附件最多 ${MAX_ATTACH} 个，已忽略超出的 ${overflow} 个`)
    } catch (e) {
      showToast(`选择文件失败：${String((e && e.message) || e)}`)
    }
  }

  return { pickAttachNow }
}

// ---- cbox 拖入 ----
// 计数器而不是布尔：dragenter/dragleave 会在**子元素之间**来回触发（textarea/chip 都算），
// 只看最后一次 leave 会抖成「闪边框」；进 1 出 1，减到 0 才算真的离开。
function useAttachDrag(props, files) {
  const { addFiles } = files

  const dragDepthRef = useRef(0)
  const [dragging, setDragging] = useState(false)

  // 只认文件拖入：拖文本/链接（text/plain、text/uri-list…）一律不管，别抢 textarea 的选区。
  function dragHasFiles(e) {
    const types = (e.dataTransfer && e.dataTransfer.types) || []
    // types 是 DOMStringList，用 Array.from 才能稳妥地 in 判断（部分环境没有 contains）。
    return Array.from(types).includes('Files')
  }

  function onDragEnter(e) {
    if (!dragHasFiles(e)) return
    e.preventDefault()
    dragDepthRef.current += 1
    setDragging(true)
  }

  function onDragOver(e) {
    if (!dragHasFiles(e)) return
    // 不 preventDefault 浏览器会直接打开文件（丢掉当前页面），必须拦。
    e.preventDefault()
    setDragging(true)
  }

  function onDragLeave(e) {
    if (!dragHasFiles(e)) return
    dragDepthRef.current = Math.max(0, dragDepthRef.current - 1)
    if (dragDepthRef.current === 0) setDragging(false)
  }

  function onDrop(e) {
    if (!dragHasFiles(e)) return
    e.preventDefault()
    dragDepthRef.current = 0
    setDragging(false)
    const files = e.dataTransfer.files
    if (files && files.length) addFiles(files)
  }

  return { dragging, onDragEnter, onDragLeave, onDragOver, onDrop }
}

function useAttachImages(props) {
  const { images, onImagesChange } = props

  // ---- 图片 ----
  // pick_images 回包路径数组并入图片列表的唯一入口：按小写路径去重（Windows 路径大小写不敏感），
  // 封顶 MAX_IMAGES（超出丢弃并 toast，静默截断 = 界面说谎）。
  function addImagePaths(paths) {
    const list = Array.isArray(paths) ? paths.filter((p) => p && typeof p === 'string') : []
    if (!list.length) return
    const seen = new Set(images.map((p) => p.toLowerCase()))
    const pickedPaths = []
    let dup = 0
    for (const p of list) {
      const key = p.toLowerCase()
      if (seen.has(key)) { dup += 1; continue }
      seen.add(key)
      pickedPaths.push(p)
    }
    const room = Math.max(0, MAX_IMAGES - images.length)
    const overflow = Math.max(0, pickedPaths.length - room)
    const accepted = pickedPaths.slice(0, room)
    if (accepted.length) onImagesChange([...images, ...accepted])
    if (overflow > 0) {
      showToast(`图片最多 ${MAX_IMAGES} 张，已忽略超出的 ${overflow} 张`)
    } else if (accepted.length > 0) {
      showToast(`已添加 ${accepted.length} 张图片${dup ? `（跳过重复 ${dup} 张）` : ''}`)
    } else if (dup > 0) {
      showToast('所选图片已在列表中，未重复添加')
    }
  }

  // 🖼 chip → 原生图片选择对话框（pick_images）。取消（paths 空）静默收场（不是错误）；
  // 通道失败（dev 预览无壳 / 对话框创建失败）必须 toast —— 「点了没反应」比报错更糟。
  async function pickNow() {
    try {
      const res = await pickImages({ title: '选择图片' })
      addImagePaths((res && res.paths) || [])
    } catch (e) {
      showToast(`选择图片失败：${String((e && e.message) || e)}`)
    }
  }

  function removeImage(path) {
    onImagesChange(images.filter((p) => p !== path))
  }

  return { addImagePaths, pickNow, removeImage }
}

export function useAttachPicker(props) {
  const state = useAttachState()
  const files = useAttachFiles(props, state)
  const pick = useAttachPick(props, state)
  const drag = useAttachDrag(props, files)
  const imgs = useAttachImages(props)

  return {
    dragging: drag.dragging,
    fileInputRef: state.fileInputRef,
    attBusy: state.attBusy,
    setAttBusy: state.setAttBusy,
    onDragEnter: drag.onDragEnter,
    onDragOver: drag.onDragOver,
    onDragLeave: drag.onDragLeave,
    onDrop: drag.onDrop,
    addFiles: files.addFiles,
    removeAttach: files.removeAttach,
    addImagePaths: imgs.addImagePaths,
    pickNow: imgs.pickNow,
    removeImage: imgs.removeImage,
    pickAttachNow: pick.pickAttachNow,
  }
}