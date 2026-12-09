// AppBar.jsx — Z-app 顶部应用栏（TUI 无此带；桌面窗口新增；高 var(--bar-h) = 44px，网格 1fr auto 1fr）
// 整片作为 drag handle：按住任意空白位置即可拖动主窗体（mousedown **一次性**发 start_drag，C++ sink 进系统 SC_MOVE 模态循环 ⇒ 移动 / 跨屏 / 分屏 / Esc 取消全由 USER32 处理，前端**零逐帧发包**）。
// 🔴 三按钮（min/max/close）在最右，按钮内 data-no-drag="1" 不触发拖动；AppBar 是**唯一**标题栏（WS_POPUP|WS_THICKFRAME）。🔴 **双击标题区切最大化归原生层**（判在 start_drag 链里：第一次按下就进 SC_MOVE 模态循环，mouseup 被吃掉 ⇒ 页面收不到 dblclick，前端判不了）⇒ 前端**不得**再在 dblclick 上发 max_window。
import { useCallback } from 'react'
import { Icon } from '../shared/icons'
import { callGlobalBridge } from '../../../lib/bridge'
// AppBar 的 IPC 发包与拖动手势。
function useAppBarIpc() {
  // ---- IPC：发包（fire-and-forget）----
  // dev 预览下 cppBridge 不可用 → Promise.reject；rejection 没 catch 会触发 console.error。
  //   用 fireForget helper 统一吞掉（真桌面壳里 IPC 真实到达 C++ 时正常 resolve）。
  const fireForget = useCallback((cmd, params) => {
    callGlobalBridge(cmd, params).catch(() => {})
  }, [])
  const sendMin = useCallback(() => { fireForget('min_window', {}) }, [fireForget])
  const sendMax = useCallback(() => { fireForget('max_window', {}) }, [fireForget])
  const sendClose = useCallback(() => { fireForget('close_window', {}) }, [fireForget])
  // 「隐藏到托盘」：主窗隐藏、通知区留图标（**不是**退出；关闭按钮逻辑不变）。
  const sendHideToTray = useCallback(() => { fireForget('hide_window', {}) }, [fireForget])

  // ---- 拖动手势（一次性 start_drag，系统接管移动）----
  // onMouseDown 发一条 start_drag 即完事：C++ sink 进系统 SC_MOVE 模态循环，
  // 按住期间的移动 / 跨屏 / 松手全部由 USER32 处理，前端不再监听 mousemove/mouseup。
  const onBarMouseDown = useCallback((e) => {
    // 标记 data-no-drag 的元素不启动拖动（按钮 / 输入 / 命令面板）
    if (e.target && e.target.closest && e.target.closest('[data-no-drag="1"]')) return
    // 仅左键（button===0）；右键/中键不抓
    if (e.button !== 0) return
    // 携带**按下点**屏幕坐标（原生标题栏语义 = 以按下点为抓点锚定）。
    //   不发的话 C++ 端只能 GetCursorPos（handler 时刻）⇒ 「按下→IPC 到达」这 10~30ms 的
    //   光标位移被吃掉，拖动手感上就是"按下后顿一下"。
    fireForget('start_drag', { x: Math.round(e.screenX), y: Math.round(e.screenY) })
    e.preventDefault()
  }, [fireForget])
  return { fireForget, sendMin, sendMax, sendClose, sendHideToTray, onBarMouseDown }
}

// 左：logo + 应用名 + 左栏 toggle
function AppBarLeft(props) {
  const { appName, workspace, onToggleRail, railOpen } = props
  return (
      <div className="z-appbar-l">
        <span className="z-logo">{appName.slice(0, 1)}</span>
        <span className="z-appbar-name">
          {appName}
          {workspace ? <span className="z-appbar-ws"> · {workspace.name}</span> : null}
        </span>
        <span className="z-vdiv" />
        <button
          className={`z-ibtn${railOpen ? ' on' : ''}`}
          data-no-drag="1"
          // 左栏点这个按钮**直接隐藏**（不是折叠成 44px 条）。
          title="显示 / 隐藏 对话列表（Ctrl+B）"
          aria-label="显示或隐藏 对话列表"
          aria-pressed={!!railOpen}
          onClick={onToggleRail}
        >
          <Icon name="panel" />
        </button>
      </div>
  )
}

// 右：命令面板 + 主题切换 + 窗体三按钮
// 容器**不带** data-no-drag —— data-no-drag 下放到每个控件本身（下面每个 button 都各自带），
//   语义才对：「这个控件不拖窗体」而非「这一列不拖窗体」。
function AppBarRight(props) {
  const { onCommandPalette, onToggleTheme, onToggleAux, auxOpen, bar } = props
  return (
    <div className="z-appbar-r">
        <button
          className="z-cmdk"
          data-no-drag="1"
          onClick={onCommandPalette}
          disabled={!onCommandPalette}
          title={onCommandPalette ? '搜索或运行命令（Ctrl+K）' : '命令面板（未实现）'}
        >
          <Icon name="search" size={14} />
          <span className="z-cmdk-label">搜索或运行命令</span>
          <span className="z-cmdk-keys"><kbd>Ctrl</kbd><kbd>K</kbd></span>
        </button>
        <span className="z-vdiv" />
        <button className="z-ibtn" data-no-drag="1" title="切换配色" aria-label="切换配色" onClick={onToggleTheme}>
          <Icon name="sun" />
        </button>
        {/* 「隐藏辅助区」开关（在「切换配色」右侧）。
            控制右侧辅助区（AuxPane）显隐；图标：开 = panelClose 语义沿用 panel，aria 反映状态。 */}
        <button
          className={`z-ibtn${auxOpen === false ? '' : ' on'}`}
          data-no-drag="1"
          title={auxOpen === false ? '显示辅助区' : '隐藏辅助区'}
          aria-label={auxOpen === false ? '显示辅助区' : '隐藏辅助区'}
          aria-pressed={auxOpen !== false}
          onClick={() => onToggleAux && onToggleAux()}
        >
          <Icon name="panel" />
        </button>
        <span className="z-vdiv" />
      <WindowButtons bar={bar} />
    </div>
  )
}

// 去原生标题栏后，这三个按钮是**唯一**的窗体控制入口。
function WindowButtons(props) {
  const { bar } = props
  return (
    <>
        <button className="z-wbtn" data-no-drag="1" title="最小化"
                aria-label="最小化" onClick={bar.sendMin}>
          <Icon name="min" size={14} />
        </button>
        <button className="z-wbtn" data-no-drag="1" title="最大化 / 还原（双击 AppBar 标题区也可）"
                aria-label="最大化或还原" onClick={bar.sendMax}>
          <Icon name="max" size={14} />
        </button>
        <button className="z-wbtn close" data-no-drag="1" title="关闭"
                aria-label="关闭" onClick={bar.sendClose}>
          <Icon name="close" size={14} />
        </button>
        {/* 「隐藏到托盘」：在关闭按钮**右侧**（用户 2026-11-04 要求）。
            点了不退出 —— 主窗隐藏、通知区留图标，双击图标唤回界面。 */}
        <button className="z-wbtn" data-no-drag="1" title="隐藏到托盘（双击托盘图标可唤回）"
                aria-label="隐藏到托盘" onClick={bar.sendHideToTray}>
          <Icon name="tray" size={14} />
        </button>
    </>
  )
}
export default function AppBar({
  appName = 'memoc',
  workspace,
  onCommandPalette,
  onToggleRail,
  railOpen = true,
  onToggleTheme,
  onToggleAux,        // 辅助区（AuxPane）显隐开关
  auxOpen = true,     // 辅助区当前是否展开
}) {
  const bar = useAppBarIpc()
  return (
    <div
      className="z-appbar"
      role="banner"
      onMouseDown={bar.onBarMouseDown}
      // 鼠标在 AppBar 移动时取消浏览器的默认文本选择 + 拖图片行为（拖动时会出现蓝色选框 / 拖影）
      style={{ userSelect: 'none', WebkitUserSelect: 'none', cursor: 'grab' }}
    >
      <AppBarLeft appName={appName} workspace={workspace} onToggleRail={onToggleRail} railOpen={railOpen} />
      {/* 中：留空（视觉上居中靠 z-appbar grid auto 列占位）*/}
      <AppBarRight
        onCommandPalette={onCommandPalette}
        onToggleTheme={onToggleTheme}
        onToggleAux={onToggleAux}
        auxOpen={auxOpen}
        bar={bar}
      />
    </div>
  )
}