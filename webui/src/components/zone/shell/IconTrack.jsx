// IconTrack.jsx — Z7 最右图标轨道（宽 var(--z7-w) = 45px，DOM 里是 .z-body 最后一个子元素）
// 🔴 2026-11-01：上部（命令面板下面）放**辅助区页签启动器**——点一下切换对应 aux 页签
//    （没开就开、已开就关）；原轨道「警告/错误」（切 Z2 日志页）与「下载」两按钮已撤：功能并入启动器。
import { Icon } from '../shared/icons'
import { AUX_LAUNCHERS, AUX_TAB_META } from '../../../lib/auxTools'

export default function IconTrack({ counts, auxTabs, onOpenAuxTab, onOpenProcs, onOpenRuntime }) {
  const alerts = counts.alerts || 0
  return (
    <div className="rail" aria-label="Z7 IconTrack" role="toolbar">
      <button className="rb" title="命令面板（未实现）" aria-label="命令面板" disabled>
        <Icon name="search" />
      </button>

      <AuxLaunchers auxTabs={auxTabs} onOpenAuxTab={onOpenAuxTab} alerts={alerts} />

      <span className="sp" />
      <span className="rsep" />

      <TrackTools onOpenProcs={onOpenProcs} onOpenRuntime={onOpenRuntime} />
    </div>
  )
}

// 上部的辅助区页签启动器：点一下 = 切换对应页签（该页签开着时按钮高亮 = 开关的「开」态）。
function AuxLaunchers({ auxTabs, onOpenAuxTab, alerts }) {
  const open = Array.isArray(auxTabs) ? auxTabs : []
  return (
    <>
      {AUX_LAUNCHERS.map((t) => {
        const meta = AUX_TAB_META[t]
        return (
          <button
            key={t}
            className={`rb${open.includes(t) ? ' on' : ''}`}
            title={`${meta.title}（辅助区页签）`}
            aria-label={meta.aria}
            onClick={() => onOpenAuxTab && onOpenAuxTab(t)}
            disabled={!onOpenAuxTab}
          >
            <Icon name={meta.icon} />
            {t === 'alert' && alerts > 0 ? <span className="badge warn">{alerts}</span> : null}
          </button>
        )
      })}
    </>
  )
}

// 轨道下方的工具按钮组（工具链 / 语言与版本 / 设置）。
function TrackTools({ onOpenProcs, onOpenRuntime }) {
  return (
    <>
      <button
        className="rb"
        title={onOpenProcs ? '工具链 / 进程树' : '编程语言 / 工具链（未实现）'}
        aria-label="工具链"
        onClick={onOpenProcs}
        disabled={!onOpenProcs}
      >
        <Icon name="package" />
      </button>
      <button
        className="rb"
        title="语言与版本"
        aria-label="语言与版本"
        onClick={onOpenRuntime}
        disabled={!onOpenRuntime}
      >
        <Icon name="runtime" />
      </button>
      <button className="rb" title="设置（未实现）" aria-label="设置" disabled>
        <Icon name="settings" />
      </button>
    </>
  )
}
