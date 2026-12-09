// settings/model/TemplatePickerDialog.jsx —— 供应商模板选择弹窗
// 逐字移植自 memochat 的 `TemplatePickerDialog.tsx`（卡片网格 + 域名副标题不变）。
// 它是**套在设置对话框内部**的一层浮层：点遮罩 / ✕ 关闭（ESC 由外层 Modal 收 —— 已知取舍，见回报）。
import { PROVIDER_TEMPLATES, getIconStyle } from './constants'

function TemplateCard({ template, onSelect }) {
  const iconStyle = getIconStyle(template.name)
  const url = template.plans[0]?.base_url
  let host = '空白配置'
  if (url) {
    try { host = new URL(url).hostname } catch (_) { host = url }
  }
  return (
    <div className="sd-template-card" onClick={() => onSelect(template)} role="button" tabIndex={0}
      onKeyDown={(e) => { if (e.key === 'Enter') onSelect(template) }}>
      <div className="sd-template-icon" style={{ background: iconStyle.bg, color: iconStyle.color }}>
        {template.icon}
      </div>
      <div className="sd-template-name">{template.display_name}</div>
      <div className="sd-template-desc">{host}</div>
    </div>
  )
}

export function ProviderTemplateDialog({ onClose, onSelect }) {
  return (
    <div className="sd-modal-overlay" onClick={onClose}>
      <div className="sd-modal" onClick={(e) => e.stopPropagation()}>
        <div className="sd-modal-header">
          <span>选择供应商模板</span>
          <button className="sd-close" onClick={onClose}>✕</button>
        </div>
        <div className="sd-modal-body">
          <div className="sd-modal-desc">选择一个预设供应商，或从空白开始自定义配置</div>
          <div className="sd-template-grid">
            {PROVIDER_TEMPLATES.map((t) => (
              <TemplateCard key={t.name} template={t} onSelect={onSelect} />
            ))}
          </div>
        </div>
      </div>
    </div>
  )
}
