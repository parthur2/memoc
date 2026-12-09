// webui/src/components/zone/col/ComposerBar.jsx —— Z5 Composer 的底行按钮区（附件 / 图片 / 项目 / 模型 / 引用 / 发送）。
// 从 Composer.jsx 拆出（单文件 30KB 红线）；纯展示 + 事件转发，无自有状态。
// 附件放最左：它和「项目权限」一样是「本轮的输入条件」，且是用户最常点的入口。
import { Icon } from '../shared/icons'
// 底行左侧两个 chip：附件（并进 prompt 文本）与图片（vision 分片进请求体）。
function ComposerBarInputs(props) {
  const { disabled, onPickAttach, onPickImage } = props
  return (
    <>
      <button
        className="chip ico"
        title="上传文件（最多 10 个；原生对话框选的能记住路径，拖进来的重启后需重选）"
        onClick={() => onPickAttach()}
        disabled={disabled}
      >
        <Icon name="clip" size={14} />
      </button>
      {/* 图片 chip：弹原生图片选择对话框（pick_images）。
          与附件互不替代 —— 附件是「内容并进 prompt 文本」，图片是「vision 分片进请求体」。 */}
      <button
        className="chip ico"
        title="添加图片（视觉模型可识图，最多 10 张）"
        onClick={() => onPickImage()}
        disabled={disabled}
      >
        <Icon name="image" size={14} />
      </button>
    </>
  )
}

// 底行右侧：**发送按钮任何时候都在**（会话忙时它就是「排进待发队列」）。
// 会话忙时在它**左侧**额外给一个「中断本轮」—— 中断与排队是两件事，不能互相顶掉。
// 🔴 stopping = 用户已点过中断、等后端收口 ⇒ 按钮禁用并改标题（别让人反复点）。
function ComposerBarSend(props) {
  const { busy, stopping, attBusy, disabled, onStop, onSend } = props
  return (
    <>
      {busy ? (
        <button
          className="send stop"
          title={stopping ? '正在中断…（等当前步骤收尾）' : '中断本轮（Esc）'}
          onClick={onStop}
          disabled={!!stopping}
        >
          <Icon name="close" />
        </button>
      ) : null}
      <button
        className="send"
        title={attBusy ? '正在读取附件…' : (busy ? '发送（会话忙 ⇒ 排进待发队列）' : '发送（Enter）')}
        onClick={() => onSend()}
        disabled={disabled || attBusy}
      >
        <Icon name="send" />
      </button>
    </>
  )
}
export default function ComposerBar({
  narrow, disabled, busy, stopping, attBusy, refEnabled,
  onPickAttach, onPickImage, onOpenRef, onStop, onSend,
  projectMenu, modelMenu,
}) {
  return (
    <div className="cbar">
      <ComposerBarInputs
        disabled={disabled}
        onPickAttach={onPickAttach}
        onPickImage={onPickImage}
      />
      {/* 项目 chip：草稿会话（未绑定项目）= 可选下拉；已绑定项目的会话 = 只读 chip。 */}
      {projectMenu}
      {/* 模型 chip：模型库有可选项时下拉切换；为空时退回可点的只读 chip。 */}
      {modelMenu}
      <button
        className="chip ico"
        title="引用文件：把该文件内容并入本轮提问（D17）"
        onClick={() => onOpenRef()}
        disabled={disabled || !refEnabled}
      >
        <Icon name="at" size={14} />
      </button>
      <span className="sp" />
      <ComposerBarSend
        busy={busy}
        stopping={stopping}
        attBusy={attBusy}
        disabled={disabled}
        onStop={onStop}
        onSend={onSend}
      />
    </div>
  )
}