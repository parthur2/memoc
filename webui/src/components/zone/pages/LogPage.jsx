// LogPage.jsx — Z2「日志」页（消息主轴：左栏消息列表 + 右侧方框区 / 轮次详情）
// 左栏**只列 messagelist**（点一条 = 右边换那条消息的方框区）；右上 = 方框区（主 / 子 Agent / 轮次，填充深浅 = token 占用），右下 = 选中轮的详情。
// 判定（子 Agent 归属 / token 合计 / 告警）全在后端算好 ⇒ 前端只渲染；另留「层级树 / 平铺」两个老视图（工具条切换）。
import { useEffect, useMemo, useState } from 'react'
import { Icon } from '../shared/icons'
import { fmtClockMs, LEVEL } from '../../../lib/logclassify'
import { treeStats, filterTree } from '../../../lib/logTree'
import { buildBoxes, messageStats } from '../../../lib/logBoxes'
import { fmtTokens } from '../../../lib/roundUsage'
import { loadSessionMsgDetail } from '../../../lib/projects'
import LogTree from './LogTree'
import LogMsgBoxes from './LogMsgBoxes'
import LogRoundDetail from './LogRoundDetail'

// CSV 单元格转义：含逗号 / 引号 / 换行 → 双引号包裹并转义内部引号（RFC 4180）。
function csvCell(v) {
  const s = String(v == null ? '' : v)
  return /[",\r\n]/.test(s) ? '"' + s.replace(/"/g, '""') + '"' : s
}

// 导出当前**可见**行（应用了轮次 / 告警过滤后的结果）为 CSV —— 纯前端 Blob 下载，无后端依赖。
function exportCsv(rows) {
  const lines = [['time', 'log_type', 'status', 'content'].join(',')]
  for (const l of rows) {
    lines.push([
      csvCell(fmtClockMs(l.ts)),
      csvCell(l.log_type),
      csvCell(l.status === LEVEL.ERR || l.status === 'error' ? 'error' : l.status),
      csvCell(l.content),
    ].join(','))
  }
  // \uFEFF = UTF-8 BOM，Excel 打开中文不乱码。
  const blob = new Blob(['\uFEFF' + lines.join('\r\n')], { type: 'text/csv;charset=utf-8' })
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  const ts = new Date().toISOString().replace(/[:.]/g, '-').slice(0, 19)
  a.href = url
  a.download = `memoc-logs-${ts}.csv`
  document.body.appendChild(a)
  try {
    a.click()
  } finally {
    // 🔴 必须收尾：click 抛错时这个 <a> 会留在 body（节点泄漏）。
    if (a.parentNode) a.parentNode.removeChild(a)
  }
  setTimeout(() => URL.revokeObjectURL(url), 0)
}

// 工具条：视图切换 + 只看告警 + 导出（真实）+ 文件选择缺口如实标注。
function LogToolbar(props) {
  const { view, setView, logDir, shown, filter, onFilter, stats } = props
  return (
    <div className="lg-bar">
      <span className="lg-bar-t">日志</span>
      <span className="lg-bar-sub" title={logDir || ''}>
        {logDir ? `目录 ${logDir}` : '本会话日志目录：等待 paths 事件回报'}
      </span>
      <span className="sp" />
      <div className="seg">
        <button className={view === 'boxes' ? 'on' : ''} onClick={() => setView('boxes')}
          title="消息 → 方框区（主 / 子 Agent / 轮次，深浅 = token 占用）">方框视图</button>
        <button className={view === 'tree' ? 'on' : ''} onClick={() => setView('tree')}
          title="消息 → 轮次 → 明细的层级树">层级树</button>
        <button className={view === 'flat' ? 'on' : ''} onClick={() => setView('flat')}
          title="拍平的统一流表（老视图，导出格式不变）">平铺</button>
      </div>
      <button
        className={`lg-alert${filter === 'alert' ? ' on' : ''}`}
        onClick={() => onFilter(filter === 'alert' ? 'all' : 'alert')}
        title="只看告警（方框视图里告警也用角标标出）"
      >
        <Icon name="warn" size={12} />只看告警<span className="m">{stats.alerts || 0}</span>
      </button>
      <span
        className="lg-bar-note"
        title="设计稿 §5.4 的项目/会话/文件三级下拉需要后端「列日志目录内容」的命令；当前不存在，故不画点了没反应的下拉。"
      >
        文件选择：后端 RPC 未实现
      </span>
      <button
        className="z-btn"
        onClick={() => exportCsv(shown)}
        disabled={shown.length === 0}
        title={shown.length ? `导出当前可见的 ${shown.length} 行` : '没有可导出的行'}
      >
        <Icon name="download" size={13} /> 导出
      </button>
    </div>
  )
}

// 左栏：**只列 messagelist**（消息 id + 提问原文 + 轮数/子 Agent 数/告警数）。
// 点一条 ⇒ 右边画那条消息的方框区（实时消息 id=0，落库前没有方框 ⇒ 不可点）。
function LogMsgNav(props) {
  const { msgs, activeMsg, onMsg } = props
  return (
    <div className="lg-nav">
      <div className="ni-h">消息（M{'{'}msg_id{'}'}）</div>
      {msgs.length === 0 ? (
        <div className="rempty">这个会话还没有库里的历史</div>
      ) : msgs.map((m) => {
        const st = messageStats(m)
        const live = !!m.live
        return (
          <div
            key={m.key}
            className={`ni ni-msg${activeMsg === m.id ? ' on' : ''}${live ? ' live' : ''}`}
            onClick={() => { if (!live) onMsg(m.id) }}
            title={m.question || ''}
          >
            <div className="mid">{live ? '实时' : `M${m.id}`}</div>
            <div className="txt">{m.question || '（无提问）'}</div>
            <div className="sub">
              {st.rounds} 轮 · {st.agents} 子 Agent{st.alerts ? ` · ${st.alerts} 告警` : ''}
              {st.failedTokens ? ` · 失败烧掉 ${fmtTokens(st.failedTokens)} token` : ''}
            </div>
          </div>
        )
      })}
    </div>
  )
}

// 平铺视图：拍平的统一流表（oplogs + toolcalls + roundlist）。
function LogFlatList(props) {
  const { rows } = props
  return (
    <>
      <div className="lrow head">
        <span>时间</span><span>log_type</span><span>status</span><span>content</span>
      </div>
      {rows.length === 0 ? (
        <div className="rempty">这一档没有日志行</div>
      ) : (
        rows.map((l) => (
          <div key={l.key} className="lrow">
            <span className="lt">{fmtClockMs(l.ts)}</span>
            <span className="lk">{l.log_type}</span>
            <span className={`ls ${l.status === 'ok' ? 'ok' : l.status === 'pending' ? 'run' : 'bad'}`}>
              {l.status === LEVEL.ERR || l.status === 'error' ? 'error' : l.status}
            </span>
            <span className="lc">{l.content}</span>
          </div>
        ))
      )}
    </>
  )
}

// 日志页两个老视图的可见行：平铺行按轮次/告警过滤；层级树按过滤器 + 选中轮次过滤。
// 参数：logs = 平铺行；tree = 层级树；filter = 'all'|'alert'|'sub'；activeRound = 选中的轮号。
// 返回：{ shown, treeShown, stats }。
function logViews(logs, tree, filter, activeRound) {
  const isAlert = (l) => l.status !== 'ok' && l.status !== 'pending'
  const shown = logs
    .filter((l) => (activeRound == null ? true : (l.round || 0) === activeRound))
    .filter((l) => (filter === 'alert' ? isAlert(l) : true))
  const treeAll = filterTree(tree, filter)
  const treeShown = activeRound == null
    ? treeAll
    : { ...treeAll, messages: treeAll.messages.map((m) => ({
      ...m, rounds: m.rounds.filter((r) => r.no === activeRound),
    })).filter((m) => m.rounds.length) }
  return { shown, treeShown, stats: treeStats(tree) }
}

// 点左栏消息 ⇒ 按 msg_id 拉方框区数据（归属 / token 合计 / 告警都在后端算好）。
// 参数：msgId = 当前消息 id（0 = 没选）；projectId/conversationId = 取数坐标；treeSig = 树的结构签名。
// 返回：{ detail, loading }；detail = 后端回包（null = 还没取到 / 取失败）。
function useMsgDetail(msgId, projectId, conversationId, treeSig) {
  const [detail, setDetail] = useState(null)
  const [loading, setLoading] = useState(false)
  useEffect(() => {
    if (!msgId) return undefined
    let cancelled = false
    setLoading(true)
    loadSessionMsgDetail({ projectId, conversationId, messageId: msgId })
      .then((d) => { if (!cancelled) setDetail(d) })
      .catch((e) => {
        if (cancelled) return
        // eslint-disable-next-line no-console
        console.warn('[log] load_session_msgdetail 失败（方框区留空，不影响其它面板）:', e?.message)
        setDetail(null)
      })
      .finally(() => { if (!cancelled) setLoading(false) })
    return () => { cancelled = true }
  }, [msgId, projectId, conversationId, treeSig])
  return { detail, loading }
}

// 方框视图：上方框区 + 下方轮次详情（lg-body 的上下两块）。
function LogBoxView({ boxes, selKey, onSelect, loading, msgId, onlyAlert, activeKey }) {
  const all = boxes ? [...boxes.rounds] : []
  if (boxes) for (const a of boxes.agents) all.push(...a.rounds)
  const cur = all.find((b) => b.key === selKey) || null
  return (
    <div className="lgb-all">
      <div className="lgb-top">
        {loading ? <div className="rempty">正在读这条消息的 roundlist / subagentlist …</div> : null}
        {!loading && !boxes ? <div className="rempty">点左栏一条消息 ⇒ 这里画它的方框区</div> : null}
        {boxes ? (
          <LogMsgBoxes
            boxes={boxes}
            selKey={selKey}
            onSelect={onSelect}
            onlyAlert={onlyAlert}
            activeKey={activeKey}
          />
        ) : null}
      </div>
      <LogRoundDetail box={cur} msgId={msgId} />
    </div>
  )
}

// 右侧内容区：三个视图（方框 / 层级树 / 平铺）按工具条切换。
function LogBody(props) {
  const { view, boxes, selKey, onSelect, loading, msgId, onlyAlert, activeKey, treeShown, expanded, onExpand, rows } = props
  if (view === 'boxes') {
    return (
      <LogBoxView
        boxes={boxes}
        selKey={selKey}
        onSelect={onSelect}
        loading={loading}
        msgId={msgId}
        onlyAlert={onlyAlert}
        activeKey={activeKey}
      />
    )
  }
  if (view === 'tree') return <LogTree tree={treeShown} expanded={expanded} onExpand={onExpand} />
  return <LogFlatList rows={rows} />
}

// 展开态切换（明细行「展开原文」的唯一入口）。
function toggleExpanded(setExpanded, key) {
  setExpanded((prev) => {
    const next = new Set(prev)
    if (next.has(key)) next.delete(key)
    else next.add(key)
    return next
  })
}

// 点方块 ⇒ 选中（第一排是「实体」：点主/子 Agent ⇒ 第二排换成它的轮次，并落到它的第 1 轮；第二排是轮次：点谁选中谁）。
function selectBox(box, boxes, setSel, setActive) {
  if (box.kind === 'sub') {
    setActive(box.key)
    const first = box.rounds && box.rounds[0]
    setSel(first ? first.key : box.key)
    return
  }
  if (box.kind === 'main') {
    setActive('main')
    const first = boxes && boxes.rounds[0]
    setSel(first ? first.key : box.key)
    return
  }
  setSel(box.key)
}

// 方块区的选中态：选中的轮次（selKey）+ 当前展开的实体（activeKey = 'main' 或子 Agent 的 key）。
// 新数据到了 ⇒ 选中态重置（旧的轮次可能已经不在了），实体回到主方块那一组。
function useBoxSel(boxes, detail) {
  const [selKey, setSelKey] = useState('')
  const [activeKey, setActiveKey] = useState('main')
  useEffect(() => { setSelKey(''); setActiveKey('main') }, [detail])
  const onSelectBox = (box) => selectBox(box, boxes, setSelKey, setActiveKey)
  return { selKey, activeKey, onSelectBox }
}

// 选中消息的有效性：msg_id 是**会话内**的行号 ⇒ 切会话必须重置（否则查新会话查不到）。
// 🔴 重置在**渲染期**调整 state（放 useEffect 会先发一次注定失败的请求）；并校验它在当前树里。
// 返回：{ shownMsgId, setMsgId } —— shownMsgId = 校验后可用于请求与高亮的值。
function useSelectedMsgId(conversationId, msgs) {
  const [msgId, setMsgId] = useState(0)
  const [lastCid, setLastCid] = useState(conversationId)
  if (lastCid !== conversationId) {
    setLastCid(conversationId)
    setMsgId(0)
  }
  // 当前树里真实存在的消息 id 集合 —— 选中态必须落在这个集合内
  // （消息被删 / 被重新编号 / 树还没刷新到位 ⇒ 都查不到）。
  const msgIds = useMemo(() => new Set(msgs.map((m) => Number(m.id) || 0)), [msgs])
  const shownMsgId = msgIds.has(msgId) ? msgId : 0
  return { msgId, shownMsgId, setMsgId }
}

// 日志页。props：tree = 归一后的会话树；logs = 平铺行；projectId/conversationId = 取方框区用。
export default function LogPage({ on, logs, tree, activeRound, filter, onFilter, logDir, projectId, conversationId }) {
  const [view, setView] = useState('boxes')
  const [expanded, setExpanded] = useState(() => new Set())

  const msgs = (tree && tree.messages) || []
  const { shownMsgId, setMsgId } = useSelectedMsgId(conversationId, msgs)
  const { shown, treeShown, stats } = logViews(logs, tree, filter, activeRound)
  // 结构签名：只在「消息/轮次真的变了」时才重拉方框区（实时行每次刷新都会换树对象，不能当信号）。
  const treeSig = useMemo(() => msgs.map((m) => `${m.id}:${m.rounds.length}`).join('|'), [msgs])
  const { detail, loading } = useMsgDetail(shownMsgId, projectId, conversationId, treeSig)
  const boxes = useMemo(() => (detail ? buildBoxes(detail) : null), [detail])
  const { selKey, activeKey, onSelectBox } = useBoxSel(boxes, detail)

  const onExpand = (key) => toggleExpanded(setExpanded, key)

  return (
    <div className={`page${on ? ' on' : ''}`} data-page="log">
      <LogToolbar
        view={view}
        setView={setView}
        logDir={logDir}
        shown={shown}
        filter={filter}
        onFilter={onFilter}
        stats={stats}
      />
      <div className="lg">
        <LogMsgNav msgs={msgs} activeMsg={shownMsgId} onMsg={setMsgId} />
        <div className="lg-body">
          <LogBody
            view={view}
            boxes={boxes}
            selKey={selKey}
            onSelect={onSelectBox}
            loading={loading}
            msgId={shownMsgId}
            onlyAlert={filter === 'alert'}
            activeKey={activeKey}
            treeShown={treeShown}
            expanded={expanded}
            onExpand={onExpand}
            rows={shown}
          />
        </div>
      </div>
    </div>
  )
}
