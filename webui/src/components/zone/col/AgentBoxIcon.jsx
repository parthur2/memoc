// AgentBoxIcon.jsx —— Agent 方框图标（内联 SVG；造型取自 doc/images/square2.svg，颜色走 currentColor）。
// 🔴 内联而不引 svg 文件：产物是**单文件**（vite-plugin-singlefile）⇒ 外链 svg 在 file:// 下取不到 ⇒ 空白。
// 造型：圆角方块 + 实心填充 + 描边 + 顺时针流动光带；「运行中」才画光带（父级加 .running 类）。

const FRAME = 'M4,3 H20 A1.5,1.5 0 0 1 21.5,4.5 V19.5 A1.5,1.5 0 0 1 20,21 H4 A1.5,1.5 0 0 1 2.5,19.5 V4.5 A1.5,1.5 0 0 1 4,3 Z'

// 光带：沿框顺时针移动的一小段高亮（dasharray 制造「一小段亮线」的效果）。
function Sweep() {
  return (
    <g className="agbx-sweep">
      <use href="#agbx-frame" fill="none" strokeWidth="2.4" strokeLinecap="round" strokeDasharray="8 92" />
      <use href="#agbx-frame" fill="none" strokeWidth="1" strokeLinecap="round" strokeDasharray="8 92" />
      <animateTransform
        attributeName="transform"
        type="rotate"
        from="0 12 12"
        to="360 12 12"
        dur="1.8s"
        repeatCount="indefinite"
      />
    </g>
  )
}

// 一个 Agent 方框：主 Agent（红）/ 子 Agent（蓝）由父级 class 决定颜色。
export default function AgentBoxIcon({ running = false }) {
  return (
    <svg className="agbx-svg" viewBox="0 0 24 24" width="100%" height="100%" aria-hidden="true">
      <defs>
        <path id="agbx-frame" d={FRAME} pathLength="100" />
        <filter id="agbx-bloom" x="-60%" y="-60%" width="220%" height="220%">
          <feGaussianBlur stdDeviation="0.9" result="w1" />
          <feGaussianBlur in="SourceGraphic" stdDeviation="0.25" result="core" />
          <feMerge>
            <feMergeNode in="w1" />
            <feMergeNode in="core" />
          </feMerge>
        </filter>
      </defs>
      <use href="#agbx-frame" className="agbx-fill" />
      <use href="#agbx-frame" className="agbx-line" filter="url(#agbx-bloom)" />
      {running ? <Sweep /> : null}
    </svg>
  )
}
