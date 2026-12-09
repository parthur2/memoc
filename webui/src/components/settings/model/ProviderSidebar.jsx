// settings/model/ProviderSidebar.jsx —— 左栏：已配置供应商列表
// 逐字移植自 memochat 的 `ProviderSidebar.tsx`（组件与渲染不变）。
// 「N 个模型」只给**当前选中**的供应商显示真值；其余显示 '—' —— 不编一个数字冒充。
import { getIconStyle } from './constants'

function ProviderSidebarItem({ provider, active, modelCount, onSelect }) {
  const iconStyle = getIconStyle(provider.name)
  return (
    <div
      className={`sd-provider-item ${active ? 'active' : ''}`}
      onClick={() => onSelect(provider)}
      role="button"
      tabIndex={0}
      onKeyDown={(e) => { if (e.key === 'Enter' || e.key === ' ') onSelect(provider) }}
    >
      <div className="sd-provider-icon" style={{ background: iconStyle.bg, color: iconStyle.color }}>
        {provider.icon ?? provider.display_name.slice(0, 2)}
      </div>
      <div className="sd-provider-info">
        <div className="sd-provider-name">{provider.display_name}</div>
        <div className="sd-provider-count">{modelCount} 个模型</div>
      </div>
    </div>
  )
}

export function ProviderSidebar({ ctx, actions }) {
  return (
    <div className="sd-sidebar">
      <div className="sd-sidebar-title">已配置供应商</div>
      <div className="sd-sidebar-list">
        {ctx.list.providers.map((p) => (
          <ProviderSidebarItem
            key={p.id}
            provider={p}
            active={ctx.list.selectedProviderId === p.id}
            modelCount={p.id === ctx.list.selectedProviderId ? ctx.models.models.length : '—'}
            onSelect={actions.selectProvider}
          />
        ))}
        {ctx.list.providers.length === 0 && (
          <div className="sd-sidebar-empty">暂无已配置的供应商</div>
        )}
      </div>
      <div className="sd-sidebar-add">
        <button className="sd-add-btn" onClick={actions.addProvider}>+ 添加供应商</button>
      </div>
    </div>
  )
}
