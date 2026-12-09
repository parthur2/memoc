// settings/model/ModelListView.jsx —— 可用模型列表区块
// 「已保存行 + 待保存候选行」**两段渲染**，不是二选一 —— 否则只要该供应商已有一个
// 已保存模型，拉回来的候选与「+ 手动添加」的新行就一个都不画，点完「拉取模型」界面零变化。
import { modelTypeBadge } from './constants'

function ModelListHeader({ selectedCount, onToggleManual, onSelectAll, onClearAll }) {
  return (
    <div className="sd-model-header">
      <div className="sd-model-title">
        可用模型
        {selectedCount > 0 && <span className="sd-badge">{selectedCount} 已选</span>}
      </div>
      <div className="sd-model-actions">
        <button className="sd-ghost-btn" onClick={onToggleManual}>+ 手动添加</button>
        <button className="sd-ghost-btn" onClick={onSelectAll}>全选</button>
        <button className="sd-ghost-btn" onClick={onClearAll}>取消全选</button>
      </div>
    </div>
  )
}

function ManualAddModelForm(props) {
  const { manualModelId, manualModelType, onManualModelIdChange, onManualModelTypeChange, onAdd, onCancel } = props
  return (
    <div className="sd-manual-add">
      <div className="sd-manual-id">
        <label className="sd-label">模型 ID *</label>
        <input
          className="sd-input sd-input-mono"
          value={manualModelId}
          placeholder="例如: qwen-72b-chat / gpt-4o"
          onChange={(e) => onManualModelIdChange(e.target.value)}
          onKeyDown={(e) => { if (e.key === 'Enter') onAdd() }}
          autoFocus
        />
      </div>
      <div className="sd-manual-type">
        <label className="sd-label">类型</label>
        <select className="sd-select" value={manualModelType} onChange={(e) => onManualModelTypeChange(e.target.value)}>
          <option value="text">文本</option>
          <option value="reasoning">推理</option>
          <option value="multimodal">多模态</option>
          <option value="code">代码</option>
        </select>
      </div>
      <button className="sd-btn sd-btn-primary sd-btn-sm" onClick={onAdd}>添加</button>
      <button className="sd-btn sd-btn-outline sd-btn-sm" onClick={onCancel}>取消</button>
    </div>
  )
}

function ModelCheckbox({ checked }) {
  return <div className={`sd-checkbox ${checked ? 'checked' : ''}`}>{checked && <span>✓</span>}</div>
}

function ModelTypeTag({ badge }) {
  // v4：改用 modelTypeBadge 的 class 徽章（原 TYPE_COLORS 内联配色结构已删 ——
  // 一个事实源，颜色/文案都收在 constants.js 的 MODEL_TYPE_BADGE）。
  return <span className={`sd-type-tag ${badge.cls}`}>{badge.label}</span>
}

// 「全局默认」徽章：models.is_default 是**全局唯一**（全库仅 1 行 =1，见后端 saveModel），
// 文案必须带上「全局」二字 —— 否则与 api_endpoints.is_default 的「默认端点」同名混淆，
// 用户会以为只是「本供应商的默认」。
function GlobalDefaultTag({ on }) {
  if (!on) return null
  return <span className="sd-badge">全局默认</span>
}

function ModelMeta({ model }) {
  // v4：能力不再有独立开关 —— 工具/思考恒开（不显示，避免误导）；
  // 视觉 = model_type==='multimodal' 派生（唯一事实源）。
  const isVision = (model.model_type ?? 'text') === 'multimodal'
  return (
    <div className="sd-model-meta">
      {model.context_window ? <span>{Math.round(model.context_window / 1024)}K 上下文</span> : null}
      {isVision && <span>✓ 视觉</span>}
    </div>
  )
}

/** 行右侧操作按钮；点击一律 stopPropagation，否则会连带切换勾选 */
function ModelRowOps({ modelKey, onEdit, onDelete, deleteTitle }) {
  return (
    <div className="sd-model-ops">
      {onEdit && (
        <button
          className="sd-model-op"
          title="编辑模型"
          onClick={(e) => { e.stopPropagation(); onEdit() }}
        >
          ✏️
        </button>
      )}
      <button
        className="sd-model-op sd-model-op-danger"
        title={deleteTitle}
        onClick={(e) => { e.stopPropagation(); onDelete() }}
      >
        🗑
      </button>
    </div>
  )
}

function SavedModelItem({ model, checked, onToggle, onToggleDefault, onEdit, onDelete }) {
  const badge = modelTypeBadge(model.model_type ?? 'text')
  const isDefault = model.is_default === 1
  return (
    <div className="sd-model-item" onClick={() => onToggle(model.model_id)}>
      <span
        className={`sd-model-star ${isDefault ? 'on' : ''}`}
        onClick={(e) => { e.stopPropagation(); onToggleDefault(model.model_id) }}
        title={isDefault ? '全局默认模型' : '设为全局默认模型'}
      >
        {isDefault ? '★' : '☆'}
      </span>
      <ModelCheckbox checked={checked} />
      <div className="sd-model-info">
        <div className="sd-model-name">
          <span className="sd-mono">{model.model_id}</span>
          <ModelTypeTag badge={badge} />
          <GlobalDefaultTag on={isDefault} />
        </div>
        <ModelMeta model={model} />
      </div>
      <ModelRowOps
        modelKey={model.model_id}
        onEdit={() => onEdit(model)}
        onDelete={() => onDelete(model)}
        deleteTitle="删除模型"
      />
    </div>
  )
}

function FetchedModelItem({ modelId, checked, onToggle, onRemove }) {
  return (
    <div className="sd-model-item" onClick={() => onToggle(modelId)}>
      <ModelCheckbox checked={checked} />
      <div className="sd-model-info">
        <div className="sd-model-name">
          <span className="sd-mono">{modelId}</span>
          <ModelTypeTag badge={modelTypeBadge('text')} />
        </div>
      </div>
      <ModelRowOps
        modelKey={modelId}
        onDelete={() => onRemove(modelId)}
        deleteTitle="从候选列表移除（尚未保存）"
      />
    </div>
  )
}

function ModelListBlock(props) {
  const { models, fetchedModelIds, selectedModelIds, fetching, onToggle,
    onToggleDefault, onEdit, onDelete, onRemovePending } = props
  // 已保存的模型按 model_id 去重后，剩下的才是「待保存候选」
  const savedIds = new Set(models.map((m) => m.model_id))
  const pendingIds = fetchedModelIds.filter((id) => !savedIds.has(id))

  if (models.length === 0 && pendingIds.length === 0) {
    return (
      <div className="sd-model-empty">
        {fetching ? '正在拉取模型列表...' : '点击「拉取模型」从供应商获取可用模型'}
      </div>
    )
  }
  return (
    <div className="sd-model-list">
      {models.map((m) => (
        <SavedModelItem
          key={m.model_id}
          model={m}
          checked={selectedModelIds.has(m.model_id)}
          onToggle={onToggle}
          onToggleDefault={onToggleDefault}
          onEdit={onEdit}
          onDelete={onDelete}
        />
      ))}
      {pendingIds.length > 0 && (
        <div className="sd-model-group-hint">
          待保存的候选（{pendingIds.length}）—— 勾选后点「保存并添加」才会写进模型库
        </div>
      )}
      {pendingIds.map((modelId) => (
        <FetchedModelItem
          key={modelId}
          modelId={modelId}
          checked={selectedModelIds.has(modelId)}
          onToggle={onToggle}
          onRemove={onRemovePending}
        />
      ))}
    </div>
  )
}

export function ModelSection({ ctx, actions }) {
  const models = ctx.models
  return (
    <>
      <div className="sd-divider" />
      <ModelListHeader
        selectedCount={models.selectedModelIds.size}
        onToggleManual={actions.toggleManualAdd}
        onSelectAll={actions.selectAllModels}
        onClearAll={actions.clearSelectedModels}
      />
      {models.showManualAdd && (
        <ManualAddModelForm
          manualModelId={models.manualModelId}
          manualModelType={models.manualModelType}
          onManualModelIdChange={models.setManualModelId}
          onManualModelTypeChange={models.setManualModelType}
          onAdd={actions.addManualModel}
          onCancel={actions.closeManualAdd}
        />
      )}
      <ModelListBlock
        models={models.models}
        fetchedModelIds={models.fetchedModelIds}
        selectedModelIds={models.selectedModelIds}
        fetching={models.fetching}
        onToggle={actions.toggleModelSelection}
        onToggleDefault={actions.toggleDefault}
        onEdit={actions.openModelEditor}
        onDelete={actions.deleteSavedModel}
        onRemovePending={actions.removePendingModel}
      />
    </>
  )
}
