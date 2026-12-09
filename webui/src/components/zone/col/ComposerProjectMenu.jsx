// webui/src/components/zone/col/ComposerProjectMenu.jsx —— Z5 Composer 的项目 chip / 项目下拉。
// 从 Composer.jsx 拆出（单文件 30KB 红线）；纯展示 + 事件转发，无自有状态。
// 草稿会话（未绑定项目）= 可选下拉（含「未指定项目」）；已绑定项目的会话 = 只读 chip（隐藏选择项，绑定关系发送时已定）。
import { Icon } from '../shared/icons'
// 已绑定项目时的只读 chip（无下拉）。
function ProjectReadonlyChip(props) {
  const { projectName, narrow } = props
  return (
      <button
        className={narrow ? 'chip ico' : 'chip pri'}
        aria-label={`项目权限${projectName ? ` · ${projectName}` : ''}`}
        title={`项目权限${projectName ? ` · ${projectName}` : ''}`}
      >
        <Icon name="folder" size={narrow ? 14 : 12} />
        {!narrow && <>项目权限{projectName ? ` · ${projectName}` : ''}</>}
      </button>
  )
}

// 项目 chip（窄区图标模式：只留 folder 图标，已选内容退到 title / aria-label）。
function ProjectChipButton(props) {
  const { pickedProjLabel, narrow, disabled, open, onToggle } = props
  return (
      <button
        className={narrow ? 'chip ico' : 'chip'}
        aria-haspopup="listbox"
        aria-expanded={open}
        aria-label={`本次任务归属的项目：${pickedProjLabel}`}
        title={`本次任务归属的项目：${pickedProjLabel}（发送时落库，之后不可更改）`}
        disabled={disabled}
        onClick={onToggle}
      >
        <Icon name="folder" size={narrow ? 14 : 12} />
        {!narrow && (
          <>
            项目 · {pickedProjLabel}
            <Icon name="chevDown" size={11} className={`chip-cx${open ? ' open' : ''}`} />
          </>
        )}
      </button>
  )
}

// 项目下拉列表（选项 + 「＋ 新建/打开项目」入口）。
function ProjectMenuList(props) {
  const { projOptions, pendingProjectId, onPick, onAdd } = props
  return (
        <div className="chip-menu" role="listbox" aria-label="项目列表">
          {projOptions.map((o) => (
            <button
              key={o.id}
              className={`chip-item${o.id === pendingProjectId ? ' on' : ''}`}
              role="option"
              aria-selected={o.id === pendingProjectId}
              title={o.id === 0 ? '会话将存入当前工作区的「未指定项目」' : o.name}
              onClick={() => onPick(o.id)}
            >
              <span className="chip-item-nm">{o.name}</span>
              {o.id === pendingProjectId && <Icon name="ok" size={12} />}
            </button>
          ))}
          {/* 底行「＋ 新建/打开项目」—— 原生目录对话框选目录，选中即 add_project
              登记进当前工作区并刷新本下拉（数据链在 App.composerAddProject，本组件只发信号）。 */}
          <div className="chip-sep" />
          <button
            className="chip-item"
            title="打开目录对话框选择一个本地文件夹，登记为新项目（加入当前工作区）"
            onClick={() => { if (onAdd) onAdd() }}
          >
            <Icon name="plus" size={12} />
            <span className="chip-item-nm">新建/打开项目…</span>
          </button>
        </div>
  )
}
export default function ComposerProjectMenu({
  projectSelectMode, projOptions, pickedProjLabel, pendingProjectId,
  projectName, narrow, disabled,
  open, wrapRef, onToggle, onPick, onAdd,
}) {
  if (!projectSelectMode || !projOptions.length) {
    // 已绑定项目：只读状态 chip（无下拉）。窄区同样降成图标 + 全量 title ——
    // 「项目权限 · <长项目名>」在窄列里会被截断，图标 + 悬浮提示反而信息完整。
    return (
      <ProjectReadonlyChip projectName={projectName} narrow={narrow} />
    )
  }
  // 草稿会话（未绑定项目）= 可选下拉（含「未指定项目」）。
  // 窄区图标模式：不显示「项目 · <名>」与箭头，只留 folder 图标（图标即
  // 「点开选项目」的语义），已选内容退到 title / aria-label；下拉本体不变。
  return (
    <div className="chip-wrap" ref={wrapRef}>
      <ProjectChipButton
        pickedProjLabel={pickedProjLabel}
        narrow={narrow}
        disabled={disabled}
        open={open}
        onToggle={onToggle}
      />
      {open && (
        <ProjectMenuList
          projOptions={projOptions}
          pendingProjectId={pendingProjectId}
          onPick={onPick}
          onAdd={onAdd}
        />
      )}
    </div>
  )
}