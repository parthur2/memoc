// settings/model/ModelEditDialog.jsx —— 编辑模型弹窗
// 基座是 memoc 自己的 `zone/overlays/Modal`（遮罩 + 焦点陷阱 + ESC 由它负责，这里不重复绑）。
// 模型不分类；流式输出 / 工具调用 / 思考恒开，「视觉」由模型类型派生；上下文窗口 / 最大输出 有 tag 快选。
import Modal from '../../zone/overlays/Modal'
import { MODEL_TYPE_OPTIONS, CONTEXT_WINDOW_TAGS, MAX_OUTPUT_TAGS } from './constants'

function ModelEditField({ label, value, onChange, testId, hint, mono, numeric, placeholder }) {
  return (
    <div className="sd-form-field">
      <label className="sd-label">{label}</label>
      <input
        className={`sd-input${mono ? ' sd-input-mono' : ''}`}
        data-testid={testId}
        inputMode={numeric ? 'numeric' : undefined}
        value={value}
        placeholder={placeholder}
        onChange={(e) => onChange(e.target.value)}
      />
      {hint && <div className="sd-form-hint">{hint}</div>}
    </div>
  )
}

function ModelEditSelect({ label, value, options, onChange, testId, hint }) {
  // 🔴 候选项 = 预置候选 ∪ 当前值：库里可能有历史值不在候选里，直接受控会显示成空白
  const merged = options.some((o) => o.value === value)
    ? options
    : [{ value, label: `${value}（当前值）` }, ...options]
  return (
    <div className="sd-form-field">
      <label className="sd-label">{label}</label>
      <select className="sd-select" data-testid={testId} value={value} onChange={(e) => onChange(e.target.value)}>
        {merged.map((o) => <option key={o.value} value={o.value}>{o.label}</option>)}
      </select>
      {hint && <div className="sd-form-hint">{hint}</div>}
    </div>
  )
}

function FlagToggle({ label, checked, testId, disabled, onChange }) {
  return (
    <label className={`sd-flag ${disabled ? 'sd-flag-locked' : ''}`}>
      <input
        type="checkbox"
        data-testid={testId}
        checked={checked}
        disabled={disabled}
        onChange={(e) => onChange(e.target.checked)}
      />
      <span>{label}</span>
    </label>
  )
}

function ModelEditIdentityRow({ draft, onPatch }) {
  return (
    <div className="sd-form-row">
      <ModelEditField
        label="模型 ID *"
        value={draft.modelId}
        testId="model-edit-id"
        mono
        placeholder="例如: gpt-4o / deepseek-v4-flash"
        hint="改 ID 会先删掉旧 ID 的记录再写入新 ID"
        onChange={(v) => onPatch({ modelId: v })}
      />
      <ModelEditField
        label="显示名称"
        value={draft.displayName}
        testId="model-edit-name"
        placeholder="留空则与模型 ID 相同"
        onChange={(v) => onPatch({ displayName: v })}
      />
    </div>
  )
}

// 模型类型单列一行（原「分类」下拉已删）。多模态 = 可识图的唯一入口。
function ModelEditTypeRow({ draft, onPatch }) {
  return (
    <ModelEditSelect
      label="模型类型"
      value={draft.modelType}
      testId="model-edit-type"
      options={MODEL_TYPE_OPTIONS}
      hint="选「多模态」即开启图片识别（视觉能力由类型派生）；流式/工具调用/思考对所有模型恒开"
      onChange={(v) => onPatch({ modelType: v })}
    />
  )
}

// 上下文窗口 / 最大输出 / 采样温度：输入框 + tag 快选行。
// 点 tag = 直接把数值写进输入框（受控）；再点同一个 tag 不清空（数值编辑器语义，不是开关）。
function TagQuickPick({ tags, value, onPick, testIdPrefix }) {
  return (
    <div className="sd-tag-row" role="group">
      {tags.map((t) => {
        const active = String(value) === String(t.value)
        return (
          <button
            key={t.label}
            type="button"
            className={`sd-tag${active ? ' sd-tag-on' : ''}`}
            data-testid={`${testIdPrefix}-${t.label}`}
            title={`${t.label} = ${t.value} tokens`}
            onClick={() => onPick(t.value)}
          >
            {t.label}
          </button>
        )
      })}
    </div>
  )
}

function ModelEditContextRow({ draft, onPatch }) {
  return (
    <>
      <div className="sd-form-row">
        <ModelEditField
          label="上下文窗口（tokens）"
          value={draft.contextWindow}
          testId="model-edit-context"
          numeric
          placeholder="131072"
          onChange={(v) => onPatch({ contextWindow: v })}
        />
        <ModelEditField
          label="最大输出（tokens）"
          value={draft.maxOutput}
          testId="model-edit-output"
          numeric
          placeholder="8192"
          onChange={(v) => onPatch({ maxOutput: v })}
        />
      </div>
      <div className="sd-form-row">
        <div className="sd-form-field">
          <TagQuickPick tags={CONTEXT_WINDOW_TAGS} value={draft.contextWindow}
            onPick={(v) => onPatch({ contextWindow: String(v) })}
            testIdPrefix="model-tag-ctx" />
        </div>
        <div className="sd-form-field">
          <TagQuickPick tags={MAX_OUTPUT_TAGS} value={draft.maxOutput}
            onPick={(v) => onPatch({ maxOutput: String(v) })}
            testIdPrefix="model-tag-out" />
        </div>
      </div>
      <div className="sd-form-row">
        <ModelEditField
          label="采样温度 temperature"
          value={draft.temperature}
          testId="model-edit-temperature"
          numeric
          placeholder="0.7"
          hint="留空 = 用默认 0.7；范围 0.01~2.0。越低越稳定，越高越发散"
          onChange={(v) => onPatch({ temperature: v })}
        />
      </div>
    </>
  )
}

function ModelEditDefaultBlock({ draft, onPatch, alreadyDefault }) {
  return (
    <div className="sd-form-field sd-form-block">
      <FlagToggle
        label="设为全局默认模型"
        testId="model-edit-default"
        checked={draft.isDefault}
        disabled={alreadyDefault}
        onChange={(v) => onPatch({ isDefault: v })}
      />
      {alreadyDefault && (
        <div className="sd-form-hint">已是全局默认；要更换请在模型列表里点亮另一个模型的 ☆</div>
      )}
    </div>
  )
}

export function ModelEditDialog({ target, draft, saving, onPatch, onClose, onSubmit }) {
  if (!target || !draft) return null
  const alreadyDefault = target.is_default === 1
  return (
    <Modal
      open
      width={640}
      title={`编辑模型 · ${target.model_id}`}
      onClose={onClose}
      footer={
        <>
          <button className="z-btn" onClick={onClose} disabled={saving}>取消</button>
          <button className="z-btn primary" onClick={onSubmit} disabled={saving}>
            {saving ? '保存中...' : '保存修改'}
          </button>
        </>
      }
    >
      <ModelEditIdentityRow draft={draft} onPatch={onPatch} />
      <ModelEditTypeRow draft={draft} onPatch={onPatch} />
      <ModelEditContextRow draft={draft} onPatch={onPatch} />
      <ModelEditDefaultBlock draft={draft} onPatch={onPatch} alreadyDefault={alreadyDefault} />
    </Modal>
  )
}
