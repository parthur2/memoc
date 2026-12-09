// PBImageTools.jsx —— 图片查看的工具按钮组（放大 / 缩小 / 旋转 / 打开所在目录 / 复位）
// 两个位置复用同一份：文件头（.pb-vh）右侧的小号一组、全屏查看器**屏幕中下方**的大号一组。
// 🔴 缩放档位（步进 / 上下限）是**公共口径** ⇒ 统一放在 lib/zoomPan.js，图片与 mermaid 图共用一套。
import { Icon } from '../shared/icons'

// 旋转只允许 90° 的整数倍（正旋 / 反旋各一步）。
export function rotateBy(deg, delta) { return ((deg + delta) % 360 + 360) % 360 }

export default function PBImageTools({
  zoom, rot, onZoomIn, onZoomOut, onRotate, onReset, onReveal, big, showReset,
}) {
  const cls = big ? 'pb-tools big' : 'pb-tools'
  return (
    <div className={cls} role="toolbar" aria-label="图片工具">
      <button type="button" title="放大" aria-label="放大" onClick={onZoomIn}>
        <Icon name="zoomIn" size={big ? 18 : 13} />
      </button>
      <button type="button" title="缩小" aria-label="缩小" onClick={onZoomOut}>
        <Icon name="zoomOut" size={big ? 18 : 13} />
      </button>
      <button type="button" title="顺时针旋转 90°" aria-label="顺时针旋转 90 度" onClick={() => onRotate(90)}>
        <Icon name="rotateCW" size={big ? 18 : 13} />
      </button>
      <button type="button" title="逆时针旋转 90°" aria-label="逆时针旋转 90 度" onClick={() => onRotate(-90)}>
        <Icon name="rotateCCW" size={big ? 18 : 13} />
      </button>
      {showReset ? (
        <button type="button" title="复位（缩放 100% / 旋转 0°）" aria-label="复位" onClick={onReset}>
          <Icon name="refresh" size={big ? 18 : 13} />
        </button>
      ) : null}
      <button type="button" title="在资源管理器中打开所在目录" aria-label="打开所在目录" onClick={onReveal}>
        <Icon name="external" size={big ? 18 : 13} />
      </button>
      <span className="pb-tools-pct">{Math.round(zoom * 100)}%</span>
    </div>
  )
}
