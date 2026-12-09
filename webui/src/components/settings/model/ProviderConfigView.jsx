// settings/model/ProviderConfigView.jsx —— 右栏：供应商配置表单 + 底部操作条 + 空状态
// 逐字移植自 memochat 的 `ProviderConfigView.tsx`：字段零件在 ProviderFormFields.jsx，
// 模型列表在 ModelListView.jsx，本文件只做组装，不改任何 UI 行为。
import { ModelSection } from './ModelListView'
import {
  ApiKeyFetchRow,
  PlanSelector,
  ProviderBasicFields,
  ProviderConnectionFields,
  TemplateBanner,
} from './ProviderFormFields'

export function ProviderConfigForm({ ctx, actions }) {
  const { form, models } = ctx
  const template = form.template
  return (
    <>
      {template && (
        <TemplateBanner
          template={template}
          planLabel={form.selectedPlan?.plan_label ?? template.api_format}
          onReselect={actions.reselectTemplate}
        />
      )}
      {template && template.plans.length > 1 && (
        <PlanSelector
          template={template}
          selectedPlan={form.selectedPlan}
          onSelectPlan={actions.applyPlan}
        />
      )}
      <div className="sd-section-title">📋 基础配置</div>
      <ProviderBasicFields
        displayName={form.displayName}
        apiFormat={form.apiFormat}
        onDisplayNameChange={form.setDisplayName}
        onApiFormatChange={form.setApiFormat}
      />
      <ProviderConnectionFields
        baseUrl={form.baseUrl}
        onBaseUrlChange={form.setBaseUrl}
        endpoints={form.endpoints}
        selectedPlan={form.selectedPlan}
        selectedEndpoint={form.selectedEndpoint}
        useCustomEndpoint={form.useCustomEndpoint}
        customEndpoint={form.customEndpoint}
        onEndpointSelect={actions.selectEndpoint}
        onCustomEndpointChange={form.setCustomEndpoint}
      />
      <ApiKeyFetchRow
        apiKey={form.apiKey}
        fetching={models.fetching}
        onApiKeyChange={form.setApiKey}
        onFetch={actions.fetchModels}
      />
      <ModelSection ctx={ctx} actions={actions} />
    </>
  )
}

// 页内提示条：「拉取模型 / 连接测试」的结果落在这里，**不弹 toast**。
// reason 拆三行显示：后端的原话（title）→ 可执行的下一步（detail）→ 实际请求的地址（url）。
// url 是给「少没少 /v1」用的：没有它，缺前缀和 key 错在用户眼里完全同形。
export function ProviderNotice({ notice, onClose }) {
  if (!notice) return null
  const err = notice.kind !== 'ok'
  return (
    <div className={`sd-notice${err ? ' err' : ' ok'}`} role={err ? 'alert' : 'status'}>
      <span className="sd-notice-ic">{err ? '⚠' : '✅'}</span>
      <span className="sd-notice-tx">
        <b>{notice.title}</b>
        {notice.detail ? <span className="sd-notice-deta">{notice.detail}</span> : null}
        {notice.url ? <span className="sd-notice-url">请求地址：{notice.url}</span> : null}
      </span>
      <button className="sd-notice-x" onClick={onClose} aria-label="关闭提示" title="关闭提示">✕</button>
    </div>
  )
}

export function ProviderFooter({ showDelete, onDelete, onTest, onSave }) {
  return (
    <div className="sd-footer">
      <div className="sd-footer-left">
        {showDelete && (
          <button className="sd-btn sd-btn-danger sd-btn-sm" onClick={onDelete}>🗑 删除</button>
        )}
        <span className="sd-footer-hint">配置完成后点击保存</span>
      </div>
      <div className="sd-footer-right">
        <button className="sd-btn sd-btn-outline" onClick={onTest}>连接测试</button>
        <button className="sd-btn sd-btn-success" onClick={onSave}>💾 保存并添加</button>
      </div>
    </div>
  )
}

export function ModelEmptyState({ onAdd }) {
  return (
    <div className="sd-empty">
      <div className="sd-empty-icon">🤖</div>
      <div className="sd-empty-title">欢迎配置模型供应商</div>
      <div className="sd-empty-desc">点击左侧「+ 添加供应商」开始配置</div>
      <button className="sd-btn sd-btn-primary" onClick={onAdd}>+ 添加供应商</button>
    </div>
  )
}
