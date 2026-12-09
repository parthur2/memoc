// webui/src/components/zone/col/ComposerModelMenu.jsx —— Z5 Composer 的模型下拉（chip + 菜单）。
// 从 Composer.jsx 拆出（单文件 30KB 红线）；纯展示 + 事件转发，无自有状态。
// 选项来自 registry.db 的模型库（model_list_all）；选中项经 chat_start 第 3 参的 model_ref 下发给后端。模型库为空时退回可点的只读 chip（点开去补模型）。
import { Icon } from '../shared/icons'
// 模型库为空时的只读 chip（可点：直达模型配置页）。
function ModelEmptyChip(props) {
  const { model, narrow, disabled, onOpenSettings } = props
  return (
      <button
        className={narrow ? 'chip ico' : 'chip'}
        aria-label={`模型配置：当前 ${model || '模型待定'}`}
        title="模型库里没有 chat 类模型，点此打开模型配置"
        disabled={disabled}
        onClick={() => { if (onOpenSettings) onOpenSettings() }}
      >
        <Icon name="brain" size={narrow ? 14 : 12} />
        {!narrow && <>{model || '模型待定'}</>}
      </button>
  )
}

// 模型 chip（窄区图标模式：只留 brain 图标，模型名退到 title / aria-label）。
function ModelChipButton(props) {
  const { pickedLabel, narrow, disabled, open, onToggle } = props
  return (
      <button
        className={narrow ? 'chip ico' : 'chip'}
        aria-haspopup="listbox"
        aria-expanded={open}
        aria-label={`本会话使用的模型：${pickedLabel}`}
        title={`本会话使用的模型：${pickedLabel}（点一下切换）`}
        disabled={disabled}
        onClick={onToggle}
      >
        <Icon name="brain" size={narrow ? 14 : 12} />
        {!narrow && (
          <>
            {pickedLabel}
            <Icon name="chevDown" size={11} className={`chip-cx${open ? ' open' : ''}`} />
          </>
        )}
      </button>
  )
}

// 模型下拉列表（选中项 + 「模型配置」入口）。
function ModelMenuList(props) {
  const { modelList, modelId, onPick, onOpenSettings } = props
  return (
        <div className="chip-menu" role="listbox" aria-label="模型列表">
          {modelList.map((m) => (
            <button
              key={m.id}
              className={`chip-item${m.id === modelId ? ' on' : ''}`}
              role="option"
              aria-selected={m.id === modelId}
              title={m.id}
              onClick={() => onPick(m.id)}
            >
              <span className="chip-item-nm">{m.label}</span>
              {m.id === modelId && <Icon name="ok" size={12} />}
            </button>
          ))}
          {/* 菜单底行：选模型之外还得能**去配置** —— 分隔线 + 「模型配置」直达设置的模型页。
              菜单 max-height 260 + overflow-y:auto（见 zone-bands.scss），多一行照常滚动。 */}
          <div className="chip-sep" />
          <button
            className="chip-item"
            title="打开设置的「模型管理」页（增删模型 / 配置 provider）"
            onClick={() => { if (onOpenSettings) onOpenSettings() }}
          >
            <Icon name="settings" size={12} />
            <span className="chip-item-nm">模型配置</span>
          </button>
        </div>
  )
}
export default function ComposerModelMenu({
  modelList, modelId, pickedLabel, model, narrow, disabled,
  open, wrapRef, onToggle, onPick, onOpenSettings,
}) {
  if (!modelList.length) {
    // 模型库为空：仍显示运行事件回传的模型名，但**可点** ——
    // 点一下直奔模型配置页（走同一个 onOpenSettings），给出「去补模型」的出路。
    return (
      <ModelEmptyChip
        model={model}
        narrow={narrow}
        disabled={disabled}
        onOpenSettings={onOpenSettings}
      />
    )
  }
  // Z5 模型下拉：列出 registry.db 里在用的模型。
  // 选中 ⇒ 本会话接下来的请求就用它（chat_start 带上 model_ref，后端重建 planner）。
  // 后端解析不到该 id 时回落模型库的全局默认模型并留日志（不静默）。
  return (
    <div className="chip-wrap" ref={wrapRef}>
      <ModelChipButton
        pickedLabel={pickedLabel}
        narrow={narrow}
        disabled={disabled}
        open={open}
        onToggle={onToggle}
      />
      {open && (
        <ModelMenuList
          modelList={modelList}
          modelId={modelId}
          onPick={onPick}
          onOpenSettings={onOpenSettings}
        />
      )}
    </div>
  )
}