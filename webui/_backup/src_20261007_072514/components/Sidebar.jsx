// 简单内联 SVG 图标，避免依赖图标库
const Icon = ({ path, size = 18 }) => (
  <svg width={size} height={size} viewBox="0 0 24 24" fill="none" stroke="currentColor"
    strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">
    {path}
  </svg>
)

const ITEMS = [
  {
    id: 'chat', label: '聊天',
    icon: <Icon path={<><path d="M21 11.5a8.38 8.38 0 0 1-.9 3.8 8.5 8.5 0 0 1-7.6 4.7 8.38 8.38 0 0 1-3.8-.9L3 21l1.9-5.7a8.38 8.38 0 0 1-.9-3.8 8.5 8.5 0 0 1 4.7-7.6 8.38 8.38 0 0 1 3.8-.9h.5a8.48 8.48 0 0 1 8 8v.5z" /></>} />,
  },
  {
    id: 'exec', label: '子进程测试台',
    icon: <Icon path={<><polyline points="4 17 10 11 4 5" /><line x1="12" y1="19" x2="20" y2="19" /></>} />,
  },
  {
    id: 'form', label: '进程管理',
    icon: <Icon path={<><rect x="3" y="3" width="18" height="18" rx="3" /><path d="M9 3v18" /></>} />,
  },
  {
    id: 'demo', label: '样式首页',
    icon: <Icon path={<><circle cx="13.5" cy="6.5" r=".5" /><circle cx="17.5" cy="10.5" r=".5" /><circle cx="8.5" cy="7.5" r=".5" /><circle cx="6.5" cy="12.5" r=".5" /><path d="M12 2C6.5 2 2 6.5 2 12s4.5 10 10 10c.926 0 1.648-.746 1.648-1.688 0-.437-.18-.835-.437-1.125-.29-.289-.438-.652-.438-1.125a1.64 1.64 0 0 1 1.668-1.668h1.996c3.051 0 5.555-2.503 5.555-5.554C21.965 6.012 17.461 2 12 2z" /></>} />,
  },
]

export default function Sidebar({ view, onSelect }) {
  return (
    <aside className="w-56 shrink-0 border-r border-white/10 p-4 flex flex-col gap-1.5">
      <div className="px-3 py-2 mb-2 text-xs font-semibold tracking-wider text-slate-400 uppercase">
        ProcGroup Chat
      </div>
      {ITEMS.map((it) => (
        <button key={it.id} onClick={() => onSelect(it.id)}
          className={`btn-nav ${view === it.id ? 'active' : 'inactive'}`}>
          <span className="text-slate-300">{it.icon}</span>
          <span>{it.label}</span>
        </button>
      ))}
    </aside>
  )
}
