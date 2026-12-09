// SettingsDialog.jsx —— 设置对话框本体（左侧菜单 + 右侧内容区，模态）
// 基座用 memoc 自己的 `zone/overlays/Modal`（遮罩 + 卡片 + ESC + 焦点陷阱）—— **不自己再绑一遍** ESC / 遮罩点击。
// 🔴 菜单 id 与归一化一律走 `./menu.js`（冻结契约）；未知 tab ⇒ `normalizeSettingsTab()` 兜底到默认页，**不渲染「未知页面」白屏**。
import { useEffect, useState } from 'react'
import Modal from '../zone/overlays/Modal'
import { SETTINGS_MENU, normalizeSettingsTab } from './menu'
import { t } from '../../lib/i18n'
import { useI18n } from '../../lib/useI18n'
import GeneralSettings from './GeneralSettings'
import ModelManagement from './ModelManagement'
import SkillSettings from './SkillSettings'
import ContextSettings from './ContextSettings'
import AboutSettings from './AboutSettings'

const DIALOG_WIDTH = 880

function SettingsMenuButton({ id, label, icon, active, child, onSelect }) {
  return (
    <button
      className={`sd-menu-item ${child ? 'sd-menu-child ' : ''}${active ? 'active' : ''}`}
      onClick={() => onSelect(id)}
      data-testid={`settings-menu-${id}`}
    >
      <span className="sd-menu-icon">{icon}</span>
      <span className="sd-menu-label">{label}</span>
    </button>
  )
}

function SettingsMenu({ items, activeId, onSelect }) {
  return (
    <div className="sd-menu">
      {items.map((item) => (
        <div key={item.id}>
          <SettingsMenuButton
            id={item.id}
            label={item.labelKey ? t(item.labelKey) : item.label}
            icon={item.icon}
            active={activeId === item.id}
            onSelect={onSelect}
          />
          {/* 二级项：今天 SETTINGS_MENU 没有 children，结构先留着（缩进渲染） */}
          {item.children && item.children.length > 0 && (
            <div className="sd-menu-children">
              {item.children.map((child) => (
                <SettingsMenuButton
                  key={child.id}
                  id={child.id}
                  label={child.labelKey ? t(child.labelKey) : child.label}
                  icon={child.icon}
                  active={activeId === child.id}
                  child
                  onSelect={onSelect}
                />
              ))}
            </div>
          )}
        </div>
      ))}
    </div>
  )
}

/** 右栏路由：未知 id 在进这里之前已被 normalizeSettingsTab 兜底 ⇒ 不会落到「未知页面」 */
function SettingsContent({ activeId, theme, onThemeChange, onClose }) {
  if (activeId === 'general') {
    return <GeneralSettings theme={theme} onThemeChange={onThemeChange} onClose={onClose} />
  }
  if (activeId === 'models') return <ModelManagement />
  if (activeId === 'skills') return <SkillSettings />
  if (activeId === 'context') return <ContextSettings />
  return <AboutSettings />
}

export default function SettingsDialog({ open, tab, theme, onThemeChange, onClose }) {
  useI18n()
  const [activeId, setActiveId] = useState(() => normalizeSettingsTab(tab))

  // 打开时按外部传入的 tab 定位；tab 未指定（普通设置入口）时保留用户上次停的页签。
  // 为什么不是 `useEffect(() => setActiveId(...), [tab])`：
  //   ① 连续两次从「模型配置」进来 tab 都是 'models' —— 依赖没变 effect 不跑，不会重新定位；
  //   ② 关闭时 App 把 tab 归 undefined，会把用户手动停的页签重置掉（界面说谎）。
  // 故加上 `open &&` 与 `tab !== undefined` 两个条件：只有「真的带着目标页打开」才动 activeId。
  useEffect(() => { if (open && tab !== undefined) setActiveId(normalizeSettingsTab(tab)) }, [open, tab])

  return (
    <Modal open={open} title={t('settings.dialog.title')} subtitle={t('settings.dialog.subtitle')} onClose={onClose} width={DIALOG_WIDTH}>
      <div className="sd-body">
        <SettingsMenu items={SETTINGS_MENU} activeId={activeId} onSelect={setActiveId} />
        <div className="sd-content">
          <SettingsContent
            activeId={activeId}
            theme={theme}
            onThemeChange={onThemeChange}
            onClose={onClose}
          />
        </div>
      </div>
    </Modal>
  )
}
