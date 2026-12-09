import React from 'react'
import { createRoot } from 'react-dom/client'
import App from './App'
import ErrorBoundary from './components/shared/ErrorBoundary'
import { installMemGuard } from './lib/memGuard'
import { installTrayBridge } from './lib/trayBridge'
import './styles/main.scss'
// 🔴 样式引入放在根模块：zone.scss 及其定义的整套 token
//    （:root{--panel/--line/--ink-*/--accent-*/--bar-h/--side-w}）随根模块进构建产物，
//    与「哪个组件活着」解耦。
import './styles/zone.scss'
import './styles/zone-bands.scss'

// 🔴 必须在 render 之前装：渲染进程内存水位事件是 C++ 随时推来的，
//    装晚了 ⇒ 挂载前那一下高水位会丢 ⇒ 页面该降级时没降级。
installMemGuard()
// 托盘右键菜单的派发器（C++ 调 window.__memocTrayAction）—— 同样要早于首帧装上。
installTrayBridge()

createRoot(document.getElementById('root')).render(
  <React.StrictMode>
    {/* 🔴 根级错误边界：没有它，任一处提交期异常都会让 React 卸载整棵树 = 全白屏。
        有了它，最坏也只是整页换成兜底面板（带「重试 / 重载页面」两个出口）。 */}
    <ErrorBoundary label="应用" full>
      <App />
    </ErrorBoundary>
  </React.StrictMode>
)
