// clipboard.js —— 把一段文本复制到系统剪贴板（异步 API 优先，失败回落 execCommand）。

// 回落通道：临时 textarea + execCommand('copy')（非安全上下文 / 无焦点 / 异步 API 被拒时用）。
function legacyCopy(s) {
  let ta = null
  try {
    ta = document.createElement('textarea')
    ta.value = s
    ta.setAttribute('readonly', '')
    ta.style.position = 'fixed'
    ta.style.left = '-9999px'
    document.body.appendChild(ta)
    ta.select()
    return document.execCommand('copy') === true
  } catch (e) {
    return false
  } finally {
    // 🔴 必须收尾：execCommand 抛错时这个 textarea 会永久留在 body（节点泄漏）。
    //   用 parentNode 判一次 —— 它可能已经不在 body 里了（那时 removeChild 会抛）。
    if (ta && ta.parentNode) ta.parentNode.removeChild(ta)
  }
}

// 复制文本到剪贴板。参数：text = 要复制的文本（null/undefined ⇒ 空串）。返回：是否成功。
export async function copyText(text) {
  const s = text == null ? '' : String(text)
  if (!s) return false
  try {
    if (navigator.clipboard && navigator.clipboard.writeText) {
      await navigator.clipboard.writeText(s)
      return true
    }
  } catch (e) {
    return legacyCopy(s)
  }
  return legacyCopy(s)
}
