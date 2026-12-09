// ErrorBoundary.jsx —— 渲染期异常（含 React 提交期）的兜底闸门：出错只降级**本区域**，不再整树卸载（白屏）。
// 兜底面板给「重试」（重挂子树）与「重载页面」两个出口；错误同时落 console（CEF 的 [console] 通道 ⇒ 事后可取证）。
import { Component } from 'react'

// 兜底面板：错误摘要 + 两个出口按钮。
// 参数：label = 区域名；error = 捕获到的错误；onRetry = 重挂子树；full = 整屏铺满（根级边界用）。
// 返回：兜底 UI。
function BoundaryFallback({ label, error, onRetry, full }) {
  const msg = String((error && error.message) || error || '未知错误')
  return (
    <div className={full ? 'err-guard err-guard-full' : 'err-guard'} role="alert" aria-label={label}>
      <div className="err-guard-t">{label}出错了</div>
      <div className="err-guard-m">{msg}</div>
      <div className="err-guard-a">
        <button type="button" onClick={onRetry}>重试</button>
        <button type="button" onClick={() => window.location.reload()}>重载页面</button>
      </div>
    </div>
  )
}

// 错误边界：捕获子树的渲染期异常（React 提交期抛错也会被兜住），只把本区域换成兜底面板。
// 参数：label = 区域名；resetKey = 变了就清掉错误（切会话/换文件后自动恢复）；children = 子树。
export default class ErrorBoundary extends Component {
  constructor(props) {
    super(props)
    this.state = { error: null }
    this.onRetry = this.onRetry.bind(this)
  }

  static getDerivedStateFromError(error) {
    return { error }
  }

  componentDidCatch(error, info) {
    // eslint-disable-next-line no-console
    console.error('[error-boundary]', this.props.label || '', error, (info && info.componentStack) || '')
  }

  componentDidUpdate(prev) {
    if (prev.resetKey !== this.props.resetKey && this.state.error) this.setState({ error: null })
  }

  onRetry() {
    this.setState({ error: null })
  }

  render() {
    const { error } = this.state
    if (!error) return this.props.children
    const label = this.props.label || '这块区域'
    return <BoundaryFallback label={label} error={error} onRetry={this.onRetry} full={this.props.full} />
  }
}
