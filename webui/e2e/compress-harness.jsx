// compress-harness.jsx —— 对话区「正在压缩上下文..」提示的真 DOM 挂载点
//
// 只挂两处：压缩中 / 没压缩，用来断言「压缩时才有提示」+「提示居中」。
import { createRoot } from 'react-dom/client'
import Conv from '../src/components/zone/col/Conv'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

const msg = (id, text) => ({ id, role: 'user', content: text, time: '10:00:00' })

createRoot(document.getElementById('root')).render(
  // 🔴 必须挂 .z-shell：对话区样式（bands/shell_d.scss）都是 include 进 .z-shell 的
  //    ⇒ 没有这层祖先，.compress-tip 的居中样式不生效（真实应用里有这层）。
  <div className="z-shell">
    <div className="case" data-case="compress-on">
      <Conv
        messages={[msg('m1', '把这个目录压缩一下')]}
        feed={[]}
        busy
        agentName="main"
        round={1}
        compressing
        compressLabel="正在压缩上下文"
      />
    </div>
    <div className="case" data-case="compress-off">
      <Conv
        messages={[msg('m2', '普通一轮')]}
        feed={[]}
        busy={false}
        agentName="main"
        round={1}
      />
    </div>
  </div>
)
