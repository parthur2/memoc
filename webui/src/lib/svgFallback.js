// svgFallback.js —— SVG 的**兜底渲染**：把源码变成一张能显示的图。
// ⚠ 安全：清洗不能省 —— `<img src="data:...">` 里的 SVG 走「图片模式」（脚本不执行），
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
const KILLER_TAGS = 'script, foreignObject, iframe, object, embed, handler';

// 会被剥掉的属性名（值不是 # 开头就剥 —— 只留同文档内引用）。
const URL_ATTRS = ['href', 'xlink:href', 'src', 'data'];

// 从 style 属性里抽出所有 url(...) 的目标。
function styleUrlTargets(val) {
  const out = []
  const re = /url\(\s*['"]?([^'")]+)['"]?\s*\)/gi
  let m
  while ((m = re.exec(val)) !== null) out.push(m[1].trim())
  return out
}

// 清洗一个 SVG 元素：去危险元素 / 事件属性 / 外链引用。
export function sanitizeSvg(svg) {
  if (!svg) return svg
  for (const n of Array.from(svg.querySelectorAll(KILLER_TAGS))) n.remove()
  const all = [svg].concat(Array.from(svg.querySelectorAll('*')))
  for (const el of all) {
    for (const attr of Array.from(el.attributes || [])) {
      const name = String(attr.name || '').toLowerCase()
      const val = String(attr.value || '')
      if (name.startsWith('on')) { el.removeAttribute(attr.name); continue }
      if (URL_ATTRS.indexOf(name) >= 0 && val.indexOf('#') !== 0) { el.removeAttribute(attr.name); continue }
      if (name === 'style' && styleUrlTargets(val).some((u) => u.indexOf('#') !== 0)) {
        el.removeAttribute(attr.name)
      }
    }
  }
  return svg
}

// 解析 XML 报错文本 ⇒ 「第 N 行第 M 列」+ 原因（Chromium 的 parsererror 文本里带位置）。
export function describeXmlError(parserErrorText, sourceText) {
  const t = String(parserErrorText || '')
  const pos = t.match(/line\s+(\d+)\s+at\s+column\s+(\d+)/i)
  const reason = (t.match(/column\s+\d+:\s*([^\n]*)/i) || [])[1] || ''
  const parts = []
  if (pos) parts.push('第 %s 行第 %s 列' % (pos[1], pos[2]))
  else parts.push('XML 解析失败')
  if (reason) parts.push(reason.trim())
  const out = parts.join('：')
  const line = pos ? String(sourceText || '').split('\n')[Number(pos[1]) - 1] : ''
  return { message: out, line: (line || '').trim().slice(0, 160) }
}

// 源码 → 可渲染的 data URL。返回 { src, error, errorLine }。
//   src 为空 ⇒ 兜底也救不回来（error 里带可操作的诊断）。
export function resolveSvgSrc(text) {
  const raw = String(text || '')
  if (!raw.trim()) return { src: '', error: 'SVG 文件是空的', errorLine: '' }
  let svg = null
  let xmlErrorText = ''
  const strict = new DOMParser().parseFromString(raw, 'image/svg+xml')
  const perr = strict.querySelector('parsererror')
  if (perr) {
    xmlErrorText = perr.textContent || ''
  } else if (strict.documentElement && strict.documentElement.nodeName.toLowerCase() === 'svg') {
    svg = strict.documentElement
  }
  if (!svg) {
    const html = new DOMParser().parseFromString(raw, 'text/html')
    svg = html.querySelector('svg')
  }
  if (!svg) {
    const d = describeXmlError(xmlErrorText, raw)
    return { src: '', error: d.message, errorLine: d.line }
  }
  sanitizeSvg(svg)
  let out = ''
  try {
    out = new XMLSerializer().serializeToString(svg)
  } catch (e) {
    return { src: '', error: 'SVG 序列化失败：' + (e?.message || e), errorLine: '' }
  }
  if (!out) return { src: '', error: 'SVG 序列化结果为空', errorLine: '' }
  return { src: 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(out), error: '', errorLine: '' }
}
