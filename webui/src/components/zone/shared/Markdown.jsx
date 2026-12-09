// Markdown.jsx —— 把 lib/markdown.js 的纯数据树渲染成 React 元素
// 带：Z3L（对话区气泡正文）+ 工具①项目浏览（.md 文件预览）+ aux「文件查看」（.md 预览）；放在 zone/shared/ —— 各分区共用同一套渲染层，不各写一份。
// 解析在 lib/markdown.js（纯函数，可独立单测），本文件只做「树 → 元素」的映射；🔴 不用 dangerouslySetInnerHTML 渲染**正文**（唯一例外 = 已转义的高亮结果）。
import { useMemo } from 'react'
import { parseMarkdown } from '../../../lib/markdown'
import { highlightCode } from '../../../lib/codeHighlight'
import MermaidBlock from './MermaidBlock'
import MdLink from './MdLink'
import { MdLinkCtx, useMdLinkCtx } from './MdLinkCtx'

// markdown 围栏语言标注 → highlight.js 语言名（别名归一化）。
// '' = 纯文本（不高亮）；'mermaid' 由 MermaidBlock 单独处理。
const MD_LANG_ALIAS = {
  'c++': 'cpp', 'c': 'c', 'c#': 'csharp', 'csharp': 'csharp', 'objc': 'objectivec',
  'js': 'javascript', 'javascript': 'javascript', 'node': 'javascript', 'nodejs': 'javascript',
  'jsx': 'javascript', 'ts': 'typescript', 'typescript': 'typescript', 'tsx': 'typescript',
  'py': 'python', 'python': 'python', 'php': 'php', 'go': 'go', 'golang': 'go',
  'rust': 'rust', 'rs': 'rust', 'ruby': 'ruby', 'rb': 'ruby', 'lua': 'lua', 'perl': 'perl',
  'sh': 'bash', 'shell': 'bash', 'bash': 'bash', 'zsh': 'bash', 'console': 'bash', 'powershell': 'powershell',
  'html': 'xml', 'xml': 'xml', 'svg': 'xml', 'vue': 'xml',
  'css': 'css', 'scss': 'scss', 'less': 'less', 'json': 'json', 'yaml': 'yaml', 'yml': 'yaml',
  'toml': 'ini', 'ini': 'ini', 'sql': 'sql', 'md': 'markdown', 'markdown': 'markdown',
  'mermaid': 'mermaid', 'text': '', 'plaintext': '', 'txt': '', 'log': '',
}

export function normalizeMdLang(lang) {
  const l = String(lang || '').trim().toLowerCase()
  if (!l) return ''
  if (l in MD_LANG_ALIAS) return MD_LANG_ALIAS[l]
  return l
}

// 行内节点 → React 元素数组。
function renderInline(nodes, keyBase) {
  if (!Array.isArray(nodes)) return null
  return nodes.map((n, i) => {
    const key = `${keyBase}-${i}`
    if (!n) return null
    if (n.t === 'code') return <code key={key} className="md-code">{n.v}</code>
    if (n.t === 'strong') return <strong key={key}>{renderInline(n.kids, key)}</strong>
    if (n.t === 'em') return <em key={key}>{renderInline(n.kids, key)}</em>
    if (n.t === 'link') {
      return (
        <MdLink key={key} href={n.href}>
          {renderInline(n.kids, key)}
        </MdLink>
      )
    }
    return <span key={key}>{n.v}</span>
  })
}

// 列对齐 → 样式类（'l'/'c'/'r'；缺省不设类，走默认左对齐）。
function alignClass(align, idx) {
  const a = Array.isArray(align) ? align[idx] : null
  return a ? `md-a-${a}` : ''
}

// 表格：表头行 + 数据行。列数由表头决定（数据行多了截断、少了补空）。
function renderTable(b, key) {
  const head = Array.isArray(b.head) ? b.head : []
  const rows = Array.isArray(b.rows) ? b.rows : []
  return (
    <div key={key} className="md-table-wrap">
      <table className="md-table">
        <thead>
          <tr>
            {head.map((cell, j) => (
              <th key={`${key}-h${j}`} className={alignClass(b.align, j)}>
                {renderInline(cell, `${key}-h${j}`)}
              </th>
            ))}
          </tr>
        </thead>
        <tbody>
          {rows.map((row, r) => (
            <tr key={`${key}-r${r}`}>
              {row.map((cell, c) => (
                <td key={`${key}-r${r}c${c}`} className={alignClass(b.align, c)}>
                  {renderInline(cell, `${key}-r${r}c${c}`)}
                </td>
              ))}
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  )
}

// 代码块 → 元素（mermaid 围栏渲染成图；其余走高亮 / 原样输出）。
function renderCodeBlock(b, key) {
    const lang = normalizeMdLang(b.lang)
    // mermaid 围栏 ⇒ 渲染成图（带缩放），不是代码块。
    if (lang === 'mermaid') {
      // 🔴 围栏未闭合（流式写到一半）⇒ 只出占位、**不调 mermaid**：
      //    半截源码必然解析失败 ⇒ 满屏红框；闭合后自动切真图。
      return <MermaidBlock key={key} code={b.v} closed={b.closed !== false} />
    }
    const html = highlightCode(b.v, lang)
    return (
      <pre key={key} className="md-pre">
        {b.lang ? <span className="md-lang">{b.lang}</span> : null}
        {html
          ? <code className="hljs" dangerouslySetInnerHTML={{ __html: html }} />
          : <code>{b.v}</code>}
      </pre>
    )
  }

// 块节点 → React 元素数组。
function renderBlocks(blocks, keyBase) {
  if (!Array.isArray(blocks)) return null
  return blocks.map((b, i) => {
    const key = `${keyBase}-b${i}`
    if (!b) return null
    if (b.t === 'h') {
      const Tag = `h${Math.min(6, Math.max(1, b.level || 1))}`
      return <Tag key={key} className="md-h">{renderInline(b.kids, key)}</Tag>
    }
    if (b.t === 'code') return renderCodeBlock(b, key)
    if (b.t === 'ul' || b.t === 'ol') {
      const Tag = b.t === 'ol' ? 'ol' : 'ul'
      return (
        <Tag key={key} className="md-list">
          {(b.items || []).map((item, j) => (
            <li key={`${key}-i${j}`}>{renderInline(item, `${key}-i${j}`)}</li>
          ))}
        </Tag>
      )
    }
    if (b.t === 'quote') {
      return (
        <blockquote key={key} className="md-quote">
          {renderBlocks(b.blocks, key)}
        </blockquote>
      )
    }
    if (b.t === 'hr') return <hr key={key} className="md-hr" />
    if (b.t === 'table') return renderTable(b, key)
    return (
      <p key={key} className="md-p">
        {renderInline(b.kids, key)}
      </p>
    )
  })
}

// 对话区正文：把一段（可能正在流式到达的）Markdown 文本渲染成元素。
// basePath = 本文档的**文件路径**（相对链接按它所在目录解析）；没有就退回壳体层的项目根。
// 🔴 两处 useMemo：不 memo 的话每条 delta 都会重解析每个块（O(文本长度)）并重建元素树 ⇒ 二次复杂度。
export default function Markdown({ text, className = '', basePath = '' }) {
  const blocks = useMemo(() => parseMarkdown(text), [text])
  const outer = useMdLinkCtx()
  const ctx = useMemo(
    () => ({ ...(outer || {}), basePath: basePath || (outer && outer.basePath) || '' }),
    [outer, basePath],
  )
  const body = useMemo(() => renderBlocks(blocks, 'md'), [blocks])
  return (
    <MdLinkCtx.Provider value={ctx}>
      <div className={`md${className ? ` ${className}` : ''}`}>
        {body}
      </div>
    </MdLinkCtx.Provider>
  )
}
