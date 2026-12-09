// MermaidBlock.jsx —— markdown 里的 ```mermaid 代码块 ⇒ 渲染成图（可缩放 / 可拖动平移 / 滚轮缩放）
// 用户 2026-10-21/22：mermaid 要带 +/- 扩大缩小；放大后按住是移动查看位置（不是选择）、滚轮用于缩放；主题跟随应用（dark / default），securityLevel 'strict' 禁脚本。
// 实现：mermaid 库**动态 import**（2MB+）⇒ 独立 chunk 只在出现 mermaid 块时加载；🔴 自动兼容（v1.34.0）：节点标签特殊字符（Rust 属性宏 `#[path]`）会让词法器报错 ⇒ 首次失败自动改带引号形态再试（用户的 md 一个字节不动）；渲染失败**如实报错**；🔴 围栏未闭合（流式半截源码）⇒ **不跑 mermaid**、只出占位（半截源码必报语法错 ⇒ 满屏红框），闭合后自动切真图。
import { useEffect, useRef, useState } from 'react'
import { Icon } from './icons'
import { fixMermaidSource } from '../../../lib/mermaidFix'
import { useZoomPan, zoomBy } from '../../../lib/zoomPan'

let seq = 0

// 应用当前主题（暗 → mermaid dark；浅/白/灰 → mermaid default）。
function currentTheme() {
  const shell = document.querySelector('.z-shell')
  const t = (shell && shell.getAttribute('data-theme'))
    || document.documentElement.getAttribute('data-theme')
  return t === 'light' || t === 'white' || t === 'gray' ? 'default' : 'dark'
}

// 渲染一次 mermaid：先按原样渲染；失败则**自动兼容**（标签加引号）再试一次。
//   两次都失败 ⇒ 抛出最后一次的错（由上层如实显示）。
async function renderMermaid(mermaid, id, raw) {
  try {
    const out = await mermaid.render(id, raw)
    return { svg: (out && out.svg) || '', fixed: 0 }
  } catch (e1) {
    const fx = fixMermaidSource(raw)
    if (!fx.fixed) throw e1
    const out2 = await mermaid.render(id + 'x', fx.code)
    return { svg: (out2 && out2.svg) || '', fixed: fx.fixed }
  }
}

// mermaid 渲染：动态加载库 + 渲染成 SVG；失败**如实报错**（不显示空白块）。
// 🔴 ready=false（围栏未闭合）⇒ 整个 effect 直接跳过：不 import mermaid、不解析半截源码。
function useMermaidSvg(code, id, ready) {
  const [svg, setSvg] = useState('')
  const [err, setErr] = useState('')
  const [fixed, setFixed] = useState(0)

  useEffect(() => {
    let cancelled = false
    setErr('')
    setSvg('')
    setFixed(0)
    if (!ready) return () => { cancelled = true }
    async function run() {
      try {
        const mod = await import('mermaid')
        const mermaid = mod.default || mod
        mermaid.initialize({
          startOnLoad: false,
          securityLevel: 'strict',
          theme: currentTheme(),
          suppressErrorRendering: true,
        })
        const r = await renderMermaid(mermaid, id, String(code || ''))
        if (!cancelled) { setSvg(r.svg); setFixed(r.fixed) }
      } catch (e) {
        if (!cancelled) setErr(e?.message || String(e))
      }
    }
    run()
    return () => { cancelled = true }
  }, [code, id, ready])

  return { svg, err, fixed }
}

// 围栏未闭合（流式半截源码）⇒ 只出占位 + 源码，**不出图也不报错**。
function MermaidPending({ code }) {
  return (
    <div className="md-mermaid md-mermaid-pending">
      <div className="pb-gap">图表生成中…（围栏闭合后自动出图）</div>
      <pre className="md-mermaid-src">{code}</pre>
    </div>
  )
}

// 缩放工具条（常驻：渲染中也在，位置不跳）—— 与图片工具条同一口径。
function MermaidTools({ zoom, setZoom, fixed }) {
  return (
    <div className="md-mermaid-tools">
      <button type="button" title="放大" aria-label="放大"
        onClick={() => setZoom((z) => zoomBy(z, 1))}>
        <Icon name="zoomIn" size={13} />
      </button>
      <button type="button" title="缩小" aria-label="缩小"
        onClick={() => setZoom((z) => zoomBy(z, -1))}>
        <Icon name="zoomOut" size={13} />
      </button>
      <span className="md-mermaid-pct">{Math.round(zoom * 100)}%</span>
      {fixed ? (
        <span className="md-mermaid-fix" title="标签里的特殊字符已自动兼容（源文件未改动）">已自动兼容</span>
      ) : null}
    </div>
  )
}

export default function MermaidBlock({ code, closed = true }) {
  const [zoom, setZoom] = useState(1)
  const [pan, setPan] = useState({ x: 0, y: 0 })
  const idRef = useRef('')
  if (!idRef.current) {
    seq += 1
    idRef.current = `mermaid-${seq}`
  }
  const { svg, err, fixed } = useMermaidSvg(code, idRef.current, closed !== false)
  const zp = useZoomPan({ zoom, onZoom: setZoom, pan, onPan: setPan })

  // 换了图 ⇒ 缩放与平移复位（否则上一张的 400% 会带到下一张）。
  useEffect(() => { setZoom(1); setPan({ x: 0, y: 0 }) }, [code])

  if (closed === false) return <MermaidPending code={code} />
  if (err) {
    return (
      <div className="md-mermaid">
        <div className="pb-gap">mermaid 渲染失败：{err}</div>
      </div>
    )
  }
  return (
    <div className="md-mermaid">
      <MermaidTools zoom={zoom} setZoom={setZoom} fixed={fixed} />
      {/* mermaid 生成的 SVG（securityLevel=strict ⇒ 无脚本）；可拖动平移 + 滚轮缩放 */}
      {svg
        ? <div
            className={zp.dragging ? 'md-mermaid-canvas dragging' : 'md-mermaid-canvas'}
            ref={zp.attachRef}
            {...zp.bind}
            style={{ transform: zp.transform() }}
            dangerouslySetInnerHTML={{ __html: svg }} />
        : <div className="pb-empty">图表渲染中…</div>}
    </div>
  )
}
