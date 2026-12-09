// SettingsModal.jsx — 设置浮层（薄壳）
// 🔴 对外 props 保持稳定（open / theme / onThemeChange / onClose / tab）：App.jsx 在用它，改签名就得连带改 App —— 不自找那个耦合。
// 形态 = 「左侧菜单 + 右侧设置页」的模态对话框；通用设置组件在 components/settings/GeneralSettings.jsx，本文件只把 props 转交给 components/settings/SettingsDialog.jsx。
import SettingsDialog from '../../settings/SettingsDialog'

export default function SettingsModal({ open, theme = 'dark', onThemeChange, onClose, tab }) {
  return (
    <SettingsDialog
      open={open}
      tab={tab}
      theme={theme}
      onThemeChange={onThemeChange}
      onClose={onClose}
    />
  )
}
