import { useEffect, useState } from 'react'
import { bridgeAvailable, bridgeProcTree } from '../lib/bridge'

const MAX_DEPTH = 32

// ProcessView 是 UI 工具视图，不属于 chat 流；它的 cppBridge 调用需要一个非空 sid，
// C++ 端 get_proc_tree 不读 SessionEntry，只用 sid 做回包路由标签。
const PROC_SID = '__ui_proc__'

// 单节点（visited 防环，depth 上限防深递归冻结）
function Node({ pid, name, mem, children, depth, visited }) {
  const [open, setOpen] = useState(true)
  const hasChild = children && children.length > 0
  const stop = depth >= MAX_DEPTH || visited.has(pid)
  const kids = stop ? [] : (children || [])
  return (
    <div>
      <div className="proc-row" style={{ paddingLeft: depth * 18 }}>
        {hasChild
          ? <button className="proc-toggle" onClick={() => setOpen(!open)}>{open ? '▾' : '▸'}</button>
          : <span className="proc-toggle proc-leaf">•</span>}
        <span className="proc-dot" />
        <span className="proc-name">{name || '?'}</span>
        <span className="proc-pid">{pid}</span>
        <span className="proc-mem">{mem > 0 ? mem.toFixed(1) + ' MB' : ''}</span>
      </div>
      {open && kids.length > 0 && (
        <div>
          {kids.map((c) => (
            <Node key={c.pid} {...c} depth={depth + 1} visited={new Set([...visited, pid])} />
          ))}
        </div>
      )}
    </div>
  )
}

// 后端回包 → 进程数组（数组直用；字符串则 JSON.parse；解析失败抛中文错）。
function parseProcOutput(res) {
  let arr
  if (Array.isArray(res.output)) {
    arr = res.output
  } else {
    try { arr = JSON.parse(res.output || '[]') } catch (e) { throw new Error('数据解析失败') }
  }
  if (!Array.isArray(arr)) throw new Error('数据格式错误')
  return arr
}

// 进程数组 → { nodes, rootPid }：节点表 / 父子关系 / 宿主根。
function buildProcTree(arr) {
  const nodes = {}
  const children = {}
  for (const it of arr) {
    const pid = it.pid
    if (pid == null) continue
    nodes[pid] = { pid, ppid: it.ppid, name: it.name || '?', mem: it.mem || 0, children: [] }
    ;(children[it.ppid] = children[it.ppid] || []).push(pid)
  }
  for (const pid of Object.keys(nodes)) {
    nodes[pid].children = (children[pid] || []).map((c) => nodes[c]).filter(Boolean)
  }

  // 宿主根：memoc 主进程（其父进程不是 memoc）
  const pg = Object.values(nodes).filter((n) => n.name.toLowerCase().includes('memoc'))
  const pgIds = new Set(pg.map((n) => n.pid))
  let rootPid = null
  for (const n of pg) { if (!pgIds.has(n.ppid)) { rootPid = n.pid; break } }
  return { nodes, rootPid }
}

// 进程树面板：头部（刷新按钮）+ 树主体（宿主根 / 错误 / 空态）。
function ProcessPanel({ err, loading, onRefresh, root, tree }) {
  return (
  // 11 带壳体的 .z-shell .main 是 Z3 的**横向**容器（.col ‖ Z7），本组件挂在浮层里
  // 会继承到 .z-shell 作用域 ⇒ 换成等义的 Tailwind 工具类，去掉这处跨壳耦合。
  <div className="flex-1 min-w-0 flex flex-col">
    <div className="editor-tabs">
      <span className="editor-tab active">
        <svg width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round"><rect x="4" y="3" width="6" height="6" rx="1" /><rect x="14" y="3" width="6" height="6" rx="1" /><rect x="9" y="15" width="6" height="6" rx="1" /><path d="M7 9v3a3 3 0 0 0 3 3h1" /><path d="M10 9v3a3 3 0 0 0 3 3h1" /></svg>
        进程树
      </span>
      <button onClick={onRefresh} disabled={loading}
        className="ml-auto mr-1 px-2.5 py-1 rounded-md text-xs bg-[#4f8cff] text-white hover:opacity-90 disabled:opacity-40">
        {loading ? '刷新中…' : '刷新'}
      </button>
    </div>

    <div className="flex-1 overflow-y-auto px-4 py-3">
      {err && <div className="text-xs text-red-400 mb-2">{err}</div>}
      {root ? (
        <div className="proc-tree">
          <div className="text-[11px] text-slate-500 mb-2">宿主：{root.name}（PID {root.pid}）· 共 {Object.keys(tree.nodes).length} 进程</div>
          <Node {...root} depth={0} visited={new Set()} />
        </div>
      ) : (
        !loading && !err && <div className="text-xs text-slate-500">未找到宿主进程树。</div>
      )}
    </div>
  </div>
  )
}

export default function ProcessView() {
  // { nodes, rootPid }
  const [tree, setTree] = useState(null)
  const [err, setErr] = useState('')
  const [loading, setLoading] = useState(false)

  async function load() {
    setLoading(true); setErr('')
    if (!bridgeAvailable()) {
      setErr('cppBridge 不可用：请在 memoc 桌面壳内运行（浏览器预览拿不到进程）')
      setLoading(false)
      return
    }
    try {
      const res = await bridgeProcTree(PROC_SID)
      const arr = parseProcOutput(res)
      setTree(buildProcTree(arr))
    } catch (e) {
      setErr('查询失败：' + e.message)
    }
    setLoading(false)
  }

  useEffect(() => { load() }, [])

  const root = tree && tree.rootPid != null ? tree.nodes[tree.rootPid] : null

  return <ProcessPanel err={err} loading={loading} onRefresh={load} root={root} tree={tree} />
}
