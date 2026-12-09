// SweepButton.jsx — 「立即清扫」（保留期 sweep，设计稿 §5.5 / §5.6）的唯一控件
// 后端命令 sweep_now 已落地（src/midware/project_bridge.cpp::cmdSweepNow）；颜色走 CSS 变量，文案中文。
// 🔴 设计稿要「显示预计删除条数与体积**后**再执行」，但后端**没有**预演/预估接口（只有真扫）⇒ 本控件不假造预估数；改为**两步确认**，扫完**回报真实删除条数**。
import { useState } from 'react'
import { sweepNow } from '../../../lib/projects'
import { showToast } from '../../../lib/toast'
// 「立即清扫」的状态机（idle | confirm | running）与真扫动作。
function useSweep(onDone) {
  // idle | confirm | running
  const [phase, setPhase] = useState('idle')
  const [result, setResult] = useState(null)
  const [err, setErr] = useState('')

  async function run() {
    setPhase('running')
    setErr('')
    setResult(null)
    try {
      // 缺省参数 ⇒ 后端用配置表 ui.retention.* 的当前保留期
      const r = await sweepNow({})
      const del = {
        logRows: Number(r?.log_rows_deleted) || 0,
        sessions: Number(r?.sessions_deleted) || 0,
        dirs: Number(r?.log_dirs_trashed) || 0,
        orphanRows: Number(r?.orphan_rows_deleted) || 0,
        vacuumed: r?.vacuumed === true,
      }
      setResult(del)
      showToast(`清扫完成：删除日志行 ${del.logRows} · 会话 ${del.sessions} · 回收日志目录 ${del.dirs}${del.orphanRows ? ` · 清理残留 ${del.orphanRows}` : ''}`)
      onDone && onDone(del)
    } catch (e) {
      // 失败必须可见（库打不开时后端回 ok:false，这里抛出）。
      setErr(String((e && e.message) || e))
      showToast(`清扫失败：${(e && e.message) || e}`)
    } finally {
      setPhase('idle')
    }
  }
  return { phase, setPhase, result, setResult, err, setErr, run }
}

// 清扫结果 / 失败提示。
function SweepResultNote(props) {
  const { result, err } = props
  return (
    <>
      {result ? (
        <span className="sweep-ok">
          已删除日志行 {result.logRows} · 会话 {result.sessions} · 回收日志目录 {result.dirs}
          {result.orphanRows ? ` · 清理残留 ${result.orphanRows}` : ''}
          {result.vacuumed ? ' · 已 VACUUM' : ''}
        </span>
      ) : null}
      {err ? <span className="sweep-err" role="alert">清扫失败：{err}</span> : null}
    </>
  )
}
export default function SweepButton({ onDone, label = '立即清扫' }) {
  const sw = useSweep(onDone)
  return (
    <div className="sweep">
      {sw.phase === 'confirm' ? (
        <div className="sweep-confirm" role="alertdialog">
          <span className="sweep-warn">
            后端无「预估」接口，无法先显示预计删除条数；点击「确认清扫」将**立即执行**，删除不可恢复。
          </span>
          <button className="z-btn danger" onClick={sw.run} disabled={sw.phase === 'running'}>确认清扫</button>
          <button className="z-btn" onClick={() => sw.setPhase('idle')}>取消</button>
        </div>
      ) : (
        <button
          className="z-btn"
          onClick={() => { sw.setPhase('confirm'); sw.setResult(null); sw.setErr('') }}
          title="按 config.ui.yaml 的保留期立即执行清扫（后端 sweep_now）"
        >
          {label}
        </button>
      )}
      {sw.phase === 'running' ? <span className="sweep-note">清扫中…</span> : null}
      <SweepResultNote result={sw.result} err={sw.err} />
    </div>
  )
}