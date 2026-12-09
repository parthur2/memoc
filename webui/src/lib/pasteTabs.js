// webui/src/lib/pasteTabs.js —— Composer 的粘贴板处理：ctrl+v 粘贴 → tab 标签。
// 图片粘贴 ⇒ 上传成文件（后端落 memoc/tmp/upfiles）⇒ tab 里记路径；文本粘贴 ⇒ tab 里记原文。
import { showToast } from './toast'
import { saveUploadedFile } from './uploadFiles'

// 粘贴板里的图片：优先取 clipboard 里的文件项（截图软件给的就是文件）。
export function imageItemOf(clipboardData) {
  const items = (clipboardData && clipboardData.items) || []
  for (const it of items) {
    if (it && it.type && it.type.indexOf('image/') === 0) {
      const f = it.getAsFile()
      if (f) return f
    }
  }
  return null
}

// 粘贴板里的纯文本。
export function textOf(clipboardData) {
  if (!clipboardData) return ''
  return clipboardData.getData('text/plain') || ''
}

// 给每个 tab 补一个稳定 id 与显示名（图片n / 文本n，n = 同类里的序号）。
export function decoratePastes(list) {
  const counts = { img: 0, text: 0 }
  return (list || []).map((p, i) => {
    const kind = p.kind === 'img' ? 'img' : 'text'
    counts[kind] += 1
    return {
      ...p,
      kind,
      id: p.id || `paste-${i}-${kind}-${counts[kind]}`,
      label: (kind === 'img' ? '图片' : '文本') + counts[kind],
    }
  })
}

// 给粘贴板内容建 tab：图片走上传，文本直接存原文。
export async function buildPasteTab(clipboardData) {
  const file = imageItemOf(clipboardData)
  if (file) {
    const res = await saveUploadedFile(file)
    return { kind: 'img', name: res.name || file.name || 'paste.png', path: res.path, size: res.size }
  }
  const text = textOf(clipboardData)
  if (!text.trim()) return null
  return { kind: 'text', name: '文本', text }
}

// 移除一个 tab（按 id）。
export function removePaste(list, id) {
  return (list || []).filter((p) => p.id !== id)
}

// 粘贴失败时给用户一句话（不静默）。
export function pasteErrorToast(e) {
  showToast('粘贴失败：' + String((e && e.message) || e))
}
