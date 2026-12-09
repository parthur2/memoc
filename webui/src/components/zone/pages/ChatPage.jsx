// ChatPage.jsx — Z2「对话」页（Z3 左栏 = Conv 的宿主）
// 本组件只渲染 .conv；「左右分栏」由 .main > .col + .splitter + .aux 实现（.conv flex:1 1 60%，中缝 + 拖动只能改 .aux 宽；.conv 与 .aux 在 DOM 上平级，都在 .main 下）。
import Conv from '../col/Conv'

export default function ChatPage({ on, conv }) {
  return (
    <div className={`page${on ? ' on' : ''}`} data-page="chat">
      <div className="ct-split">
        <Conv {...conv} />
      </div>
    </div>
  )
}
