// PBImageViewer.jsx —— 图片**全屏**查看器（覆盖整个窗口，半透明底）
// 用户 2026-10-21/22：点击图片放大到全屏 + 全屏状态在屏幕中下方也要有半透明工具行（图标按钮居中）+ 按住拖动 = 平移（不是选择）+ 滚轮 = 缩放。
// 布局：图片居中（旋转 90° 的奇数倍时宽高上限互换 ⇒ 旋转后仍完整可见）；关闭 = 点背景空白处 / 工具行末 ✕ / Esc。
import { useEffect } from 'react'
import { Icon } from '../shared/icons'
import { useZoomPan } from '../../../lib/zoomPan'
import PBImageTools from './PBImageTools'

// 全屏底部的半透明工具行：缩放 / 旋转 / 重置 / 定位 + 关闭。
function FullScreenBar({
  zoom, rot, onZoomIn, onZoomOut, onRotate, onReset, onReveal, onClose,
}) {
  return (
    <div className="pb-full-bar" onClick={(e) => e.stopPropagation()}>
      <PBImageTools
        big
        showReset
        zoom={zoom}
        rot={rot}
        onZoomIn={onZoomIn}
        onZoomOut={onZoomOut}
        onRotate={onRotate}
        onReset={onReset}
        onReveal={onReveal}
      />
      <button className="pb-full-close" type="button" title="关闭全屏" aria-label="关闭全屏" onClick={onClose}>
        <Icon name="close" size={18} />
      </button>
    </div>
  )
}

export default function PBImageViewer({
  src, name, zoom, rot, pan, onZoom, onPan,
  onZoomIn, onZoomOut, onRotate, onReset, onReveal, onClose,
}) {
  // Esc 关闭。
  useEffect(() => {
    function onKey(e) { if (e.key === 'Escape') onClose() }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [onClose])

  const zp = useZoomPan({ zoom, onZoom, pan, onPan })
  const quarter = rot % 180 !== 0
  return (
    <div
      className="pb-full"
      role="dialog"
      aria-label={`${name || '图片'} 全屏查看`}
      onClick={() => { if (zp.consumeDrag()) return; onClose() }}
    >
      <img
        className={zp.dragging ? 'pb-full-img dragging' : 'pb-full-img'}
        ref={zp.attachRef}
        {...zp.bind}
        src={src}
        alt={name || ''}
        title="拖动平移 · 滚轮缩放"
        style={{
          transform: zp.transform(`rotate(${rot}deg)`),
          maxWidth: quarter ? '78%' : '92%',
          maxHeight: quarter ? '88%' : '78%',
        }}
        onClick={(e) => e.stopPropagation()}
      />
      <FullScreenBar
        zoom={zoom}
        rot={rot}
        onZoomIn={onZoomIn}
        onZoomOut={onZoomOut}
        onRotate={onRotate}
        onReset={onReset}
        onReveal={onReveal}
        onClose={onClose}
      />
    </div>
  )
}
