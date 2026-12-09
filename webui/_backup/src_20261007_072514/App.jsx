import { useState } from 'react'
import Sidebar from './components/Sidebar'
import ChatView from './components/ChatView'
import LegacyFrame from './components/LegacyFrame'

// 旧页面（已移入 webui/public/，Vite 构建后位于 dist/ 同层），iframe 相对路径嵌入
const PAGES = {
  exec: { label: '子进程测试台', url: 'exec_test.html', desc: 'node / python / powershell 脚本测试' },
  form: { label: '进程管理',     url: 'form.html',      desc: 'ProcGroup 进程状态 / 表单' },
  demo: { label: '样式首页',     url: 'index.html',     desc: 'Tailwind + SCSS 样式示例' },
}

export default function App() {
  const [view, setView] = useState('chat')

  return (
    <div className="app-shell">
      <Sidebar view={view} onSelect={setView} />
      <main className="flex-1 overflow-hidden">
        {view === 'chat'
          ? <ChatView />
          : <LegacyFrame key={PAGES[view].url} url={PAGES[view].url} title={PAGES[view].label} />}
      </main>
    </div>
  )
}
