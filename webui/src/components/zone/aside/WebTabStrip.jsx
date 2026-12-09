// WebTabStrip.jsx —— 内置浏览器的**网址页签条**：多网址 tab + 每颗的关闭钮 + 右键批量关闭菜单。
// 🔴 页签条上的 tab 与辅助区那条「页签条」不是一回事：这里管的是**网址**（一个网址 = 一个原生 browser）。
import { useCallback, useEffect, useRef, useState } from 'react'
import { Icon } from '../shared/icons'
import { webTabIdsToClose, webTabLabel, webTabMenuItems } from '../../../lib/webBrowser'

// 一颗网址 tab：标题按钮 + 独立的关闭钮（不嵌套可点元素：点 × 不会顺带切页签）。
function WebTab({ tab, active, onSwitch, onClose, onContextMenu }) {
  const label = webTabLabel(tab)
  return (
    <span
      className={`wb-tab${active ? ' on' : ''}`}
      data-web-tab={tab.id}
      onContextMenu={(e) => onContextMenu(e, tab.id)}
    >
      <button
        className="wb-tab-m"
        type="button"
        title={tab.url || label}
        aria-label={`网址标签 ${label}`}
        aria-pressed={active}
        onClick={() => onSwitch(tab.id)}
      >
        {label}
      </button>
      <button
        className="wb-tab-x"
        type="button"
        title={`关闭「${label}」`}
        aria-label={`关闭 ${label}`}
        onClick={() => onClose(tab.id)}
      >
        <Icon name="x" size={9} />
      </button>
    </span>
  )
}

// 右键菜单：关闭右侧 / 左侧 / 其他标签（无操作可做的项不出现 ⇒ 最左的 tab 没有「关闭左侧标签」）。
function WebTabMenu({ menu, tabs, onAction, onClose }) {
  useEffect(() => {
    if (!menu) return undefined
    const away = (e) => { if (!e.target.closest('.wb-tab-menu')) onClose() }
    const key = (e) => { if (e.key === 'Escape') onClose() }
    window.addEventListener('mousedown', away)
    window.addEventListener('keydown', key)
    return () => {
      window.removeEventListener('mousedown', away)
      window.removeEventListener('keydown', key)
    }
  }, [menu, onClose])

  if (!menu) return null
  const items = webTabMenuItems(tabs, menu.tabId)
  if (!items.length) return null
  return (
    <div className="wb-tab-menu" style={{ left: menu.x, top: menu.y }} role="menu">
      {items.map((it) => (
        <button
          key={it.key}
          className="wb-menu-item"
          type="button"
          role="menuitem"
          data-menu-key={it.key}
          onClick={() => { onAction(it.key, menu.tabId); onClose() }}
        >
          {it.label}
        </button>
      ))}
    </div>
  )
}

// 网址页签条：所有网址 tab + 「新建标签页」按钮 + 右键菜单宿主。
export default function WebTabStrip(props) {
  const { tabs, activeId, onSwitch, onClose, onBulkClose, onNew } = props
  const rootRef = useRef(null)
  const [menu, setMenu] = useState(null)

  // 右键：在页签条容器里定位菜单（absolute 坐标相对容器 ⇒ 不受祖先 overflow 影响）。
  const openMenu = useCallback((e, tabId) => {
    e.preventDefault()
    const r = rootRef.current ? rootRef.current.getBoundingClientRect() : { left: 0, top: 0 }
    setMenu({ tabId, x: e.clientX - r.left, y: e.clientY - r.top })
  }, [])

  const doAction = useCallback((key, tabId) => {
    const ids = webTabIdsToClose(tabs, tabId, key)
    if (ids.length) onBulkClose(ids)
  }, [tabs, onBulkClose])

  return (
    <div className="wb-tabs" ref={rootRef}>
      {tabs.map((t) => (
        <WebTab
          key={t.id}
          tab={t}
          active={Number(t.id) === Number(activeId)}
          onSwitch={onSwitch}
          onClose={onClose}
          onContextMenu={openMenu}
        />
      ))}
      <button
        className="wb-tab-new"
        type="button"
        title="新建标签页"
        aria-label="新建标签页"
        onClick={onNew}
      >
        <Icon name="plus" size={11} />
      </button>
      <WebTabMenu
        menu={menu}
        tabs={tabs}
        onAction={doAction}
        onClose={() => setMenu(null)}
      />
    </div>
  )
}
