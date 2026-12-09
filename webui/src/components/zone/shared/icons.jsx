// icons.jsx — zone 组件共用的内联图标 + 会话状态点
// 带：跨带共用（Z-app / Z0 / Overlay）；数据：无（纯展示）；StatusDot 读 lib/projects.js 的 STATUS_META / sessionStatusMeta。
// 设计稿：memoc_layout-mockup §图标精灵（与 #i-* symbol 同源，此处内联以免依赖宿主 sprite）；⚠ 颜色一律走 currentColor（由父级 CSS 变量决定），本文件不得出现 #rrggbb。
import { sessionStatusMeta } from '../../../lib/projects'

// 状态点映射（与 projects.STATUS_META 同值；用于按 runtime_state 直接渲染）
// 契约②：生命周期态（落库 state: active|closed|error）与运行态（runtime_state: running|queued|idle）
//         是两个来源；显示优先级 error > running > queued > idle；closed 灰色不闪烁。
const STATUS_META_MAP = {
  error: { glyph: '⚠', label: '错误', cls: 'err' },
  running: { glyph: '●', label: '运行中', cls: 'run' },
  queued: { glyph: '⏳', label: '排队', cls: 'queue' },
  idle: { glyph: '✓', label: '空闲', cls: 'idle' },
  closed: { glyph: '✓', label: '已关闭', cls: 'closed' },
}
const FALLBACK = STATUS_META_MAP.idle

// name -> svg 子节点（viewBox 0 0 24 24，stroke 风格）
const PATHS = {
  plus: <path d="M12 5v14M5 12h14" />,
  minus: <path d="M5 12h14" />,
  search: <><circle cx="11" cy="11" r="7" /><path d="M20.5 20.5L16.6 16.6" /></>,
  chev: <path d="M9 6l6 6-6 6" />,
  down: <path d="M6 9l6 6 6-6" />,
  chevDown: <path d="M6 9l6 6 6-6" />,
  panel: <><rect x="3" y="4" width="18" height="16" rx="2" /><path d="M15 4v16" /></>,
  settings: <><circle cx="12" cy="12" r="3.2" /><path d="M12 3v2.2M12 18.8V21M3 12h2.2M18.8 12H21M5.6 5.6l1.6 1.6M16.8 16.8l1.6 1.6M18.4 5.6l-1.6 1.6M7.2 16.8l-1.6 1.6" /></>,
  compose: <path d="M4 20h4L20 8l-4-4L4 16v4z" />,
  close: <path d="M6 6l12 12M18 6L6 18" />,
  x: <path d="M7 7l10 10M17 7L7 17" />,
  min: <path d="M5 12h14" />,
  // 「隐藏到托盘」：向下的箭头落进托盘（下方那根横线 = 通知区）。
  tray: <><path d="M6 9l6 6 6-6" /><path d="M5 20h14" /></>,
  max: <rect x="5" y="5" width="14" height="14" rx="1.5" />,
  msg: <path d="M4 5h16v11H9l-5 4V5z" />,
  list: <path d="M8.5 6h12M8.5 12h12M8.5 18h12M3.8 6h.01M3.8 12h.01M3.8 18h.01" />,
  folder: <path d="M3.5 7.2a2 2 0 0 1 2-2h3.6l2 2h7.4a2 2 0 0 1 2 2v8.6a2 2 0 0 1-2 2H5.5a2 2 0 0 1-2-2z" />,
  trash: <><path d="M4.5 7h15M9.5 7V4.8h5V7M6.8 7l.9 13h8.6l.9-13" /></>,
  clock: <><circle cx="12" cy="12" r="8.4" /><path d="M12 7.2V12l3.2 2" /></>,
  spin: <path d="M12 3a9 9 0 1 0 9 9" />,
  warn: <><path d="M12 3.5l9 16H3z" /><path d="M12 9.5v4.2M12 17h.01" /></>,
  err: <><circle cx="12" cy="12" r="8.2" /><path d="M8.8 8.8l6.4 6.4M15.2 8.8l-6.4 6.4" /></>,
  ok: <><circle cx="12" cy="12" r="8.2" /><path d="M8.4 12.2l2.6 2.6 4.6-5.6" /></>,
  // v1.15.0 任务步骤 5 态里缺的两枚（pending 空心圆 / ignored 斜杠圆）：
  circle: <circle cx="12" cy="12" r="8.2" />,
  ignore: <><circle cx="12" cy="12" r="8.2" /><path d="M6.4 6.4l11.2 11.2" /></>,
  // v1.15.1 辅助区「任务步骤」页签图标（清单式对勾，与 list 的工具调用页签区分开）
  steps: <><path d="M4.2 6.6l1.7 1.7 3-3.4" /><path d="M11.5 7h8.3" /><path d="M4.2 12.6l1.7 1.7 3-3.4" /><path d="M11.5 13h8.3" /><path d="M4.2 18.6l1.7 1.7 3-3.4" /><path d="M11.5 19h8.3" /></>,
  sun: <><circle cx="12" cy="12" r="4" /><path d="M12 2.8v2.4M12 18.8v2.4M2.8 12h2.4M18.8 12h2.4M5.5 5.5l1.7 1.7M16.8 16.8l1.7 1.7M18.5 5.5l-1.7 1.7M7.2 16.8l-1.7 1.7" /></>,
  terminal: <path d="M5 7.5l4 4.5-4 4.5M12.5 17H19" />,
  external: <><path d="M14 4h6v6" /><path d="M20 4l-8.5 8.5" /><path d="M18 14v5a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1V7a1 1 0 0 1 1-1h5" /></>,
  more: <><circle cx="5" cy="12" r="1.1" /><circle cx="12" cy="12" r="1.1" /><circle cx="19" cy="12" r="1.1" /></>,
  // 以下取自设计稿 sprite（doc/memoc_layout-mockup-2026-10-09.html 的 <symbol id="i-*">），
  // 用于 Z2 两页 / Z3R1 / Z3R2 / Z5 / Z7 —— 路径与设计稿逐字一致，不改形。
  file: <><path d="M6 3h7l5 5v13H6z" /><path d="M13 3v5h5" /></>,
  download: <path d="M12 4v11M7.5 11l4.5 4.5L16.5 11M5 20h14" />,
  package: <><path d="M12 3l8 4.4v9.2L12 21l-8-4.4V7.4z" /><path d="M12 12l8-4.4M12 12v9M12 12L4 7.6" /></>,
  // 「语言与版本」入口图标（<> 尖括号；路径取自 doc/product/official/app/runtime_manager.md §一）。
  runtime: <><path d="M8.5 7.5L4 12l4.5 4.5" /><path d="M15.5 7.5L20 12l-4.5 4.5" /></>,
  send: <path d="M4.5 12.2l15-7.4-6.6 15-2.2-6.3z" />,
  at: <><circle cx="12" cy="12" r="3.8" /><path d="M15.8 8.2v5.3a2.9 2.9 0 0 0 5.8 0v-1.5a9.6 9.6 0 1 0-3.9 7.7" /></>,
  clip: <path d="M20.5 12.2l-8.2 8.2a5 5 0 0 1-7.1-7.1L14 4.4a3.4 3.4 0 0 1 4.8 4.8l-8.6 8.6a1.8 1.8 0 0 1-2.6-2.6l7.7-7.7" />,
  brain: <><path d="M9.5 4.5A3 3 0 0 0 6.6 8a2.8 2.8 0 0 0-1.9 5.3A3 3 0 0 0 8 18.4a2.6 2.6 0 0 0 4.6-1.3V5.9a1.4 1.4 0 0 0-1.4-1.4z" /><path d="M14.5 4.5A3 3 0 0 1 17.4 8a2.8 2.8 0 0 1 1.9 5.3A3 3 0 0 1 16 18.4a2.6 2.6 0 0 1-4.6-1.3" /></>,
  refresh: <path d="M20 12a8 8 0 1 1-2.6-5.9M20 4v5h-5" />,
  image: <><rect x="3.5" y="5" width="17" height="14" rx="2" /><circle cx="9" cy="10" r="1.6" /><path d="M4.5 16.5l4.5-4.5 3 3 3.5-3.5 4 4" /></>,
  // v1.33.0 图片查看器工具（放大 / 缩小 / 顺时针旋转 / 逆时针旋转）
  zoomIn: <><circle cx="11" cy="11" r="7" /><path d="M20.5 20.5L16.6 16.6" /><path d="M11 8.2v5.6M8.2 11h5.6" /></>,
  zoomOut: <><circle cx="11" cy="11" r="7" /><path d="M20.5 20.5L16.6 16.6" /><path d="M8.2 11h5.6" /></>,
  rotateCW: <><path d="M4.8 12a7.2 7.2 0 1 0 2.3-5.3" /><path d="M4.8 4.6V10h5.4" /></>,
  rotateCCW: <><path d="M19.2 12a7.2 7.2 0 1 1-2.3-5.3" /><path d="M19.2 4.6V10h-5.4" /></>,
  // 辅助区「内置浏览器」页签：地球（globe）+ 前进/后退箭头。
  globe: <><circle cx="12" cy="12" r="8.4" /><path d="M3.6 12h16.8" /><path d="M12 3.6c2.3 2.4 3.5 5.4 3.5 8.4s-1.2 6-3.5 8.4c-2.3-2.4-3.5-5.4-3.5-8.4s1.2-6 3.5-8.4z" /></>,
  back: <path d="M14.5 5.5L8 12l6.5 6.5" />,
  forward: <path d="M9.5 5.5L16 12l-6.5 6.5" />,
}

// Icon —— 通用内联图标。stroke 宽度默认 1.7，尺寸默认 16。
export function Icon({ name, size = 16, strokeWidth = 1.7, className = '', title }) {
  const children = PATHS[name]
  if (!children) return null
  return (
    <svg
      className={`z-ic ${className}`}
      width={size}
      height={size}
      viewBox="0 0 24 24"
      fill="none"
      stroke="currentColor"
      strokeWidth={strokeWidth}
      strokeLinecap="round"
      strokeLinejoin="round"
      aria-hidden={title ? undefined : true}
      role={title ? 'img' : undefined}
    >
      {title ? <title>{title}</title> : null}
      {children}
    </svg>
  )
}

// StatusDot —— 会话状态点（● 运行中 / ⏳ 排队 / ✓ 空闲 / ⚠ 错误）
// 设计稿 §3.1；STATUS_META 见 lib/projects.js
export function StatusDot({ session, status, title }) {
  const m = status ? (STATUS_META_MAP[status] || FALLBACK) : sessionStatusMeta(session)
  return (
    <span className={`z-dot ${m.cls}`} title={title || m.label} aria-label={m.label}>
      {m.glyph}
    </span>
  )
}
