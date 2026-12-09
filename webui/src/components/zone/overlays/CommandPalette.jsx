// CommandPalette.jsx — 命令面板浮层（Overlay，覆盖 Z3）
// 数据：commands[]（由 App.jsx 传入，每项 { id, label, icon?, keys?, keywords?, run }）都是 App 里**真实存在**的动作回调；本组件不内置任何命令，也不 pretend（无空承诺）。
// 交互：打开即聚焦输入 → 输入筛 label/keywords → ↑↓ 选择 / Enter 执行 / Esc 关闭（遮罩与关闭按钮由 Modal 基座统一提供）；复用既有 Modal 基座 class，不新造一套弹层 class。
import { useEffect, useMemo, useRef, useState } from 'react'
import Modal from './Modal'
import { Icon } from '../shared/icons'

// 命令的执行与键盘导航（↑↓ 移动选中 / Enter 执行；Esc 交给 Modal 基座）。
function usePaletteNav({ filtered, sel, setSel, active, onClose }) {
  // 先关面板再执行：命令本身可能再开另一个浮层（如「打开设置」），
  // 若反过来执行，新浮层会被随后的 onClose 一起关掉。
  function run(cmd) {
    if (!cmd) return
    onClose && onClose()
    cmd.run && cmd.run()
  }

  function onKeyDown(e) {
    const last = Math.max(filtered.length - 1, 0)
    if (e.key === 'ArrowDown') {
      e.preventDefault()
      setSel((s) => Math.min(s + 1, last))
    } else if (e.key === 'ArrowUp') {
      e.preventDefault()
      setSel((s) => Math.max(s - 1, 0))
    } else if (e.key === 'Enter') {
      e.preventDefault()
      run(active)
    }
    // Esc 交给 Modal 基座统一处理（关闭并把焦点还给触发元素），此处不重复处理
  }

  return { run, onKeyDown }
}

// 面板状态：搜索词 / 过滤结果 / 选中行 / 键盘导航。
function usePaletteState({ commands, open, onClose }) {
  const [query, setQuery] = useState('')
  const [sel, setSel] = useState(0)
  const listRef = useRef(null)

  // 每次打开复位：面板应是「待输入」态，不残留上一轮的搜索词与选中行
  useEffect(() => {
    if (open) { setQuery(''); setSel(0) }
  }, [open])

  const q = query.trim().toLowerCase()
  const filtered = useMemo(() => {
    if (!q) return commands
    return commands.filter((c) =>
      (c.label || '').toLowerCase().includes(q) ||
      (c.keywords || '').toLowerCase().includes(q))
  }, [commands, q])

  // 过滤结果一变，选中回到第一行（否则输入后 sel 会指向已消失的行）
  useEffect(() => { setSel(0) }, [q])

  // 夹取选中下标：即便上游命令数变化也不会越界
  const selSafe = Math.min(sel, Math.max(filtered.length - 1, 0))
  const active = filtered[selSafe] || null

  // 键盘挪动后把当前项滚进可视区（列表可能比面板长）
  useEffect(() => {
    const el = listRef.current?.querySelector('.z-pick-row.on')
    el?.scrollIntoView({ block: 'nearest' })
  }, [selSafe, filtered])

  // 键盘导航与执行（↑↓ / Enter）。
  const nav = usePaletteNav({ filtered, sel, setSel, active, onClose })

  return {
    query, setQuery, sel, setSel, filtered, selSafe, active,
    run: nav.run, onKeyDown: nav.onKeyDown, listRef,
  }
}

// 搜索框（输入即筛选；↑↓ / Enter 由面板统一处理）。
function PaletteSearch({ inputRef, query, onChange, onKeyDown, active }) {
  return (
    <label className="z-srch">
      <Icon name="search" size={14} />
      <input
        ref={inputRef}
        value={query}
        onChange={onChange}
        onKeyDown={onKeyDown}
        placeholder="搜索或运行命令…"
        aria-label="搜索命令"
        role="combobox"
        aria-expanded="true"
        aria-controls="z-cmd-list"
        aria-activedescendant={active ? `z-cmd-${active.id}` : undefined}
      />
    </label>
  )
}

// 命令列表（无匹配给提示；行不参与 Tab 序列）。
function CommandList({ listRef, filtered, selSafe, setSel, run }) {
  return (
    <div className="z-pick-list" id="z-cmd-list" role="listbox" aria-label="命令列表" ref={listRef}>
      {filtered.length === 0 && <div className="z-empty-hint">没有匹配的命令。</div>}
      {filtered.map((c, i) => (
        <button
          key={c.id}
          id={`z-cmd-${c.id}`}
          // 行不参与 Tab 序列：Tab 应停在输入框与关闭按钮之间，由 ↑↓ 在行间移动
          tabIndex={-1}
          className={`z-pick-row${i === selSafe ? ' on' : ''}`}
          role="option"
          aria-selected={i === selSafe}
          onMouseEnter={() => setSel(i)}
          onClick={() => run(c)}
        >
          {c.icon ? <Icon name={c.icon} size={15} className="z-pick-ic" /> : null}
          <span className="z-pick-tx"><b>{c.label}</b></span>
          {c.keys ? <span className="z-pick-keys">{c.keys}</span> : null}
        </button>
      ))}
    </div>
  )
}

export default function CommandPalette({ open, commands = [], onClose }) {
  const inputRef = useRef(null)
  const pal = usePaletteState({ commands, open, onClose })

  return (
    <Modal
      open={open}
      title="命令面板"
      subtitle="输入关键字筛选，↑↓ 选择，Enter 执行"
      onClose={onClose}
      width={560}
      initialFocusRef={inputRef}
    >
      <PaletteSearch
        inputRef={inputRef}
        query={pal.query}
        onChange={(e) => pal.setQuery(e.target.value)}
        onKeyDown={pal.onKeyDown}
        active={pal.active}
      />
      <CommandList
        listRef={pal.listRef}
        filtered={pal.filtered}
        selSafe={pal.selSafe}
        setSel={pal.setSel}
        run={pal.run}
      />
    </Modal>
  )
}
