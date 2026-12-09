// settings/model/ProviderFormFields.jsx —— 供应商配置表单的字段零件
// 逐字移植自 memochat 的 `ProviderFormFields.tsx`（组件与渲染不变），
// 内联 style 里的十六进制色一律搬到 styles/settings.scss 的类里。
import { COMMON_ENDPOINTS, getIconStyle } from './constants'

export function TemplateBanner({ template, planLabel, onReselect }) {
  const iconStyle = getIconStyle(template.name)
  return (
    <div className="sd-template-banner">
      <div className="sd-template-banner-icon" style={{ background: iconStyle.bg, color: iconStyle.color }}>
        {template.icon}
      </div>
      <div>
        <div className="sd-template-banner-name">{template.display_name}</div>
        <div className="sd-template-banner-desc">{planLabel}</div>
      </div>
      <button className="sd-ghost-btn" onClick={onReselect}>← 重新选择</button>
    </div>
  )
}

export function PlanSelector({ template, selectedPlan, onSelectPlan }) {
  return (
    <div className="sd-form-row">
      <div className="sd-form-field">
        <label className="sd-label">套餐类型</label>
        <select
          className="sd-select"
          value={selectedPlan?.plan_type ?? ''}
          onChange={(e) => {
            const plan = template.plans.find((p) => p.plan_type === e.target.value)
            if (plan) onSelectPlan(plan)
          }}
        >
          {template.plans.map((plan) => (
            <option key={plan.plan_type} value={plan.plan_type}>{plan.plan_label}</option>
          ))}
        </select>
      </div>
    </div>
  )
}

// ============================================================
// 基础配置字段
// ============================================================

export function ProviderBasicFields({ displayName, apiFormat, onDisplayNameChange, onApiFormatChange }) {
  return (
    <div className="sd-form-row">
      <div className="sd-form-field">
        <label className="sd-label">供应商名称</label>
        <input className="sd-input" value={displayName} onChange={(e) => onDisplayNameChange(e.target.value)} />
      </div>
      <div className="sd-form-field">
        <label className="sd-label">API 协议</label>
        <select className="sd-select" value={apiFormat} onChange={(e) => onApiFormatChange(e.target.value)}>
          <option value="chat_completions">OpenAI 兼容</option>
          <option value="anthropic">Anthropic 兼容</option>
        </select>
      </div>
    </div>
  )
}

/** 去掉已出现在前面的路径（同一路径只出现一次，分组按「已保存 → 模板 → 通用」的优先级） */
function uniquePaths(list, seen) {
  return list.filter((p) => {
    if (seen.has(p)) return false
    seen.add(p)
    return true
  })
}

function EndpointSelector({ endpoints, selectedPlan, selectedEndpoint, useCustomEndpoint, customEndpoint, onSelect, onCustomChange }) {
  const seen = new Set()
  const saved = uniquePaths((endpoints || []).map((e) => e.path), seen)
  const plan = uniquePaths((selectedPlan?.endpoints || []).map((e) => e.path), seen)
  const common = uniquePaths(COMMON_ENDPOINTS, seen)
  return (
    <>
      <select
        className="sd-select sd-select-endpoint"
        value={useCustomEndpoint ? '__custom__' : selectedEndpoint}
        onChange={(e) => onSelect(e.target.value)}
      >
        {saved.length > 0 && (
          <optgroup label="现有端点">
            {saved.map((path) => <option key={path} value={path}>{path}</option>)}
          </optgroup>
        )}
        {plan.length > 0 && (
          <optgroup label="模板端点">
            {plan.map((path) => <option key={path} value={path}>{path}</option>)}
          </optgroup>
        )}
        <optgroup label="通用路径">
          {common.map((path) => <option key={path} value={path}>{path}</option>)}
        </optgroup>
        <option value="__custom__">✏️ 自定义路径...</option>
      </select>
      {useCustomEndpoint && (
        <input
          className="sd-input sd-input-mt"
          value={customEndpoint}
          onChange={(e) => onCustomChange(e.target.value)}
          placeholder="输入自定义路径，例如: /api/v2/chat"
          autoFocus
        />
      )}
    </>
  )
}

export function ProviderConnectionFields(props) {
  const { baseUrl, onBaseUrlChange, endpoints, selectedPlan, selectedEndpoint, useCustomEndpoint,
    customEndpoint, onEndpointSelect, onCustomEndpointChange } = props
  return (
    <div className="sd-form-row">
      <div className="sd-form-field">
        <label className="sd-label">Base URL</label>
        <input
          className="sd-input"
          value={baseUrl}
          placeholder="https://api.example.com/v1"
          onChange={(e) => onBaseUrlChange(e.target.value)}
        />
      </div>
      <div className="sd-form-field">
        <label className="sd-label">端点路径</label>
        <EndpointSelector
          endpoints={endpoints}
          selectedPlan={selectedPlan}
          selectedEndpoint={selectedEndpoint}
          useCustomEndpoint={useCustomEndpoint}
          customEndpoint={customEndpoint}
          onSelect={onEndpointSelect}
          onCustomChange={onCustomEndpointChange}
        />
      </div>
    </div>
  )
}

export function ApiKeyFetchRow({ apiKey, fetching, onApiKeyChange, onFetch }) {
  return (
    <div className="sd-form-row">
      <div className="sd-form-field sd-form-field-2">
        <label className="sd-label">API Key *</label>
        <input
          className="sd-input"
          type="password"
          value={apiKey}
          placeholder="输入 API Key"
          onChange={(e) => onApiKeyChange(e.target.value)}
        />
      </div>
      <div className="sd-form-field sd-form-field-end">
        <button className="sd-btn sd-btn-outline sd-btn-sm" onClick={onFetch} disabled={fetching}>
          {fetching ? '⏳ 拉取中...' : '🔍 拉取模型'}
        </button>
      </div>
    </div>
  )
}
