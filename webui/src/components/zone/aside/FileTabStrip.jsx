// FileTabStrip.jsx —— aux「文件查看」的**子 tab 工具行**：一个文件一个 tab，每颗带独立关闭钮。
// 🔴 与 aux 那条「页签条」不是一回事：这里管的是**文件**（markdown 文档里的文件链接打开的那些）。
import { Icon } from '../shared/icons'
import { fileTabLabel } from '../../../lib/fileTabs'

// 一颗文件 tab：标题按钮 + 独立关闭钮（不嵌套可点元素：点 × 不会顺带切 tab）。
function FileTab({ tab, active, onSwitch, onClose }) {
  const label = fileTabLabel(tab)
  return (
    <span className={`fv-tab${active ? ' on' : ''}`} data-file-tab={tab.id}>
      <button
        className="fv-tab-m"
        type="button"
        title={tab.path || label}
        aria-label={`文件标签 ${label}`}
        aria-pressed={active}
        onClick={() => onSwitch(tab.id)}
      >
        {label}
      </button>
      <button
        className="fv-tab-x"
        type="button"
        title={`关闭「${label}」`}
        aria-label={`关闭 ${label}`}
        onClick={() => onClose(tab.id)}
      >
        <Icon name="x" size={9} />
      </button>
    </span>
  )
}

// 子 tab 工具行：所有打开的文件 + 每颗的关闭钮。
export default function FileTabStrip(props) {
  const { tabs, activeId, onSwitch, onClose } = props
  return (
    <div className="fv-tabs">
      {tabs.map((t) => (
        <FileTab
          key={t.id}
          tab={t}
          active={Number(t.id) === Number(activeId)}
          onSwitch={onSwitch}
          onClose={onClose}
        />
      ))}
    </div>
  )
}
