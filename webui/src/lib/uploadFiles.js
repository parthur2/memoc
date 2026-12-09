// webui/src/lib/uploadFiles.js —— 上传字节落盘：粘贴 / 拖入的原始文件交给后端存成文件。
// 后端把字节落到 memoc/tmp/upfiles 并回绝对路径 ⇒ 前端再用 <filelist src=...> 标签引用它。
import { bridgeAvailable, callGlobalBridge } from './bridge'

// 上传命令的专用超时：base64 载荷可能好几 MB，走默认 8s 会误伤。
const UPLOAD_TIMEOUT_MS = 60 * 1000

// File → 纯 base64（不含 data: 前缀）。读失败抛错（调用方 toast，不静默吞）。
export async function fileToBase64(file) {
  const buf = await file.arrayBuffer()
  const bytes = new Uint8Array(buf)
  let bin = ''
  const step = 0x8000
  for (let i = 0; i < bytes.length; i += step) {
    bin += String.fromCharCode.apply(null, bytes.subarray(i, i + step))
  }
  return btoa(bin)
}

// 上传一个文件到后端（落 memoc/tmp/upfiles）→ { path, name, size }。
export async function saveUploadedFile(file) {
  if (!bridgeAvailable()) {
    throw new Error('dev 预览无文件上传通道（需在 memoc 桌面壳内使用）')
  }
  const data = await fileToBase64(file)
  const res = await callGlobalBridge('save_upfile', { data, name: file.name || 'paste' }, UPLOAD_TIMEOUT_MS)
  if (res && res.ok === false) throw new Error(res.msg || 'save_upfile 失败')
  if (!res || !res.path) throw new Error('save_upfile 没有回路径')
  return res
}
