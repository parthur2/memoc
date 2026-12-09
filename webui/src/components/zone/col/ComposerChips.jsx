// webui/src/components/zone/col/ComposerChips.jsx —— Composer 的附件 / 图片 chip 行与隐藏 file input。
// 从 components/zone/col/Composer.jsx 拆出（单文件 30KB 红线）；纯展示 + 事件转发，无自有状态。

import { Icon } from '../shared/icons'
// 图片 chip 行（真实绝对路径，title 显示完整路径）。
function ComposerImageChips(props) {
  const { images, attBusy, onRemoveImage } = props
  return (
    <>
            {images.map((p) => {
              const nm = p.split(/[\\/]/).pop() || p
              return (
                <span key={p} className="catt-item" title={`${p}（vision 图片，随本轮提问发给模型）`}>
                  <Icon name="image" size={11} />
                  <span className="catt-nm">{nm}</span>
                  <button
                    className="catt-x"
                    title="移除该图片"
                    onClick={() => onRemoveImage(p)}
                    disabled={attBusy}
                  >
                    <Icon name="x" size={10} />
                  </button>
                </span>
              )
            })}
    </>
  )
}

// 附件 chip 行（stale = 草稿恢复出来但当时没有路径）。
function ComposerAttachChips(props) {
  const { attachments, attBusy, onRemoveAttach } = props
  return (
    <>
            {attachments.map((a) => (
              <span
                key={a.id}
                className={`catt-item${a.stale ? ' stale' : ''}`}
                title={a.stale
                  ? `${a.name}（加入草稿时未记录绝对路径，内容无法自动恢复，请移除后重新选择）`
                  : `${a.path || a.name}（${a.size} 字节）`}
              >
                <span className="catt-nm">{a.name}{a.stale ? '（需重选）' : ''}</span>
                <button
                  className="catt-x"
                  title="移除该附件"
                  onClick={() => onRemoveAttach(a.id)}
                  disabled={attBusy}
                >
                  <Icon name="x" size={10} />
                </button>
              </span>
            ))}
    </>
  )
}
// 粘贴板 tab 行（图片n / 文本n）：× 掉即移除这个 tab。
function ComposerPasteChips(props) {
  const { pastes, onRemovePaste } = props
  if (!pastes.length) return null
  return (
    <>
      {pastes.map((p) => (
        <span
          key={p.id}
          className="catt-item cpaste"
          title={p.kind === 'img'
            ? `${p.path}（粘贴的图片，已上传成文件，随本轮以图片形式发送）`
            : `${p.text}（粘贴的文本，随本轮原文发送）`}
        >
          {p.kind === 'img' ? <Icon name="image" size={11} /> : null}
          <span className="catt-nm">{p.label}</span>
          <button
            className="catt-x"
            title="移除这个粘贴内容"
            onClick={() => onRemovePaste(p.id)}
          >
            <Icon name="x" size={10} />
          </button>
        </span>
      ))}
    </>
  )
}

export default function ComposerChips({
  attachments, images, pastes, attBusy,
  onRemoveImage, onRemoveAttach, onRemovePaste,
  fileInputRef, onAddFiles,
}) {
  return (
    <>
        {/* 已选附件 / 图片 / 粘贴 tab 行：三者都空整行不渲染（不占高度，避免输入区无故抖动）。
            图片 chip 头部带 🖼 图标与附件区分，title 显示完整路径（截断只发生在显示层）。 */}
        {(attachments.length > 0 || images.length > 0 || pastes.length > 0) && (
          <div className="catt">
          <ComposerImageChips images={images} attBusy={attBusy} onRemoveImage={onRemoveImage} />
          <ComposerAttachChips attachments={attachments} attBusy={attBusy} onRemoveAttach={onRemoveAttach} />
          <ComposerPasteChips pastes={pastes} onRemovePaste={onRemovePaste} />
          </div>
        )}
        {/* 选文件入口：input 不显示，由附件 chip / 拖入触发；value 清空见下方 onChange 注释。 */}
        <input
          ref={fileInputRef}
          type="file"
          multiple
          style={{ display: 'none' }}
          onChange={(e) => {
            onAddFiles(e.target.files)
            // 必须清空：不清的话再选同一个文件不会触发 change（浏览器认为值没变 = 点了没反应）。
            e.target.value = ''
          }}
        />
    </>
  )
}