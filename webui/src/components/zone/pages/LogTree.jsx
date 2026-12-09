// LogTree.jsx —— Z2「日志」页的**层级视图**：消息 → 轮次 → 轮内明细
// 为什么是树：库里本来就是三级结构（messagelist → roundlist → toolcalls），之前拍平成一张表 ⇒ 看不出「哪条消息的哪一轮的哪个工具」；每一轮那行带上下文占用百分比 + 迷你进度条。
// 数据源 = lib/logTree.js 归一后的树（runmodel.logTreeOf(m)）—— 本组件只渲染不解析；🔴 2026-10-23 用户要求「直接全部展开」⇒ 消息级 / 轮次级没有折叠态，只有明细行的「展开原文」保留（且整行可点）。
import React from 'react'
import { Icon } from '../shared/icons'
import { ctxLevel, ctxText } from '../../../lib/logTree'
import { fmtTokens } from '../../../lib/roundUsage'

// 字节数 → 人类可读（1K 进位，与库里 B 同源）。
function fmtBytes(n) {
  if (!n) return '0 B'
  if (n < 1024) return `${n} B`
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)}K`
  return `${(n / 1024 / 1024).toFixed(1)}M`
}

// 毫秒 → 秒（不足 1 秒走 ms）。
function fmtMs(ms) {
  if (!ms) return '—'
  return ms < 1000 ? `${Math.round(ms)}ms` : `${(ms / 1000).toFixed(2)}s`
}

// 一行字：超长截断（完整文本放在 title 里）。
function preview(text, n) {
  const s = String(text || '').replace(/\s+/g, ' ').trim()
  return s.length > n ? `${s.slice(0, n)}…` : s
}

// 上限的出处说明（借来的上限必须讲清楚来源，不能让人当本轮真值）。
function ctxTitle(ctx) {
  if (!ctx || !ctx.known) return '上下文上限未知（模型库没填）⇒ 不显示百分比'
  if (ctx.source === 'own') return '上限 = 本轮 usage.limits.context（模型配置快照）'
  if (ctx.source === 'session') return '上限借自同会话其它轮的 usage.limits.context（本轮没有 usage 明细）'
  return '上限借自模型库 models.context_window（本轮没有 usage 明细）'
}

// 折叠集合查询：容忍 undefined / 非 Set。
// 🔴 这里一旦抛异常，React 会把整棵树卸掉 ⇒ **整个 webview 白屏**（不是日志页坏，是全没了）。
//    ⇒ 组件内一律走这个函数取展开态，不直接调 .has()。
function inSet(set, key) {
  return !!set && typeof set.has === 'function' && set.has(key)
}

// 上下文占用块：百分比 + 进度条（50% / 80% 警戒刻度）+ 实际/上限。
function CtxBlock({ ctx }) {
  const t = ctxText(ctx)
  const lv = ctxLevel(ctx.ratio, ctx.known)
  const pct = Math.min(100, ctx.ratio * 100)
  return (
    <span className="lt-ctx">
      <span className={`lt-pct ${lv}`}>{t.pct}</span>
      <span className="lt-bar"><span className={`lt-fill ${lv}`} style={{ width: `${pct}%` }} /></span>
      <span className="lt-num" title={ctxTitle(ctx)}>
        ctx {t.used}{t.limit ? ` / ${t.limit}` : ''}
        {ctx.borrowed ? ' *' : ''}
      </span>
    </span>
  )
}

// 每轮占用的迷你趋势线（消息节点右上角）。
function Spark({ rounds }) {
  const w = 112
  const h = 26
  const pad = 3
  const pts = rounds.map((r) => r.ctx).filter((c) => c.known)
  if (pts.length < 2) return null
  const max = Math.max(...pts.map((c) => c.ratio), 0.0001) * 1.35
  const step = (w - pad * 2) / (pts.length - 1)
  const xy = pts.map((c, i) => [pad + i * step, h - pad - (c.ratio / max) * (h - pad * 2)])
  const line = xy.map(([x, y]) => `${x.toFixed(1)},${y.toFixed(1)}`).join(' ')
  const last = pts[pts.length - 1]
  const color = last.ratio >= 0.8 ? 'var(--danger)' : (last.ratio >= 0.5 ? 'var(--warn)' : 'var(--ok)')
  return (
    <svg className="lt-spark" width={w} height={h} viewBox={`0 0 ${w} ${h}`} aria-hidden="true">
      <polygon
        points={`${pad},${h - pad} ${line} ${xy[xy.length - 1][0].toFixed(1)},${h - pad}`}
        fill={color} opacity=".1"
      />
      <polyline points={line} fill="none" stroke={color} strokeWidth="1.5" strokeLinejoin="round" />
      {xy.map(([x, y], i) => <circle key={i} cx={x.toFixed(1)} cy={y.toFixed(1)} r="1.6" fill={color} />)}
    </svg>
  )
}

// 明细行的「展开原文」内容块：另起一行、撑满整行宽度（用户 2026-10-23 要求）。
// onClick = 阻止冒泡（整行可点 ⇒ 块内点选/复制文字不该把这一行收起）。
function OpenBlock({ node, onClick }) {
  if (node.type === 'tool') {
    return (
      <div className="lt-open" onClick={onClick}>
        {node.items.map((t, i) => (
          <div key={i} className="lt-open-i">
            <b>#{i + 1} {t.tool_name}</b>
            {'\n'}input  {t.input || '（空）'}
            {'\n'}output {t.output || '（空）'}
            {t.errormsg ? `\nerrormsg ${t.errormsg}` : ''}
          </div>
        ))}
      </div>
    )
  }
  if (node.type === 'event') {
    return (
      <div className="lt-open" onClick={onClick}>
        {node.items.map((e, i) => <div key={i} className="lt-open-i">{e.text}</div>)}
      </div>
    )
  }
  return <div className="lt-open" onClick={onClick}>{node.text || node.emptyText || '（空）'}</div>
}

// 一条明细行（系统提示 / 输入上下文 / 思考 / 正文 / 章节 / 工具组 / 运行事件 / 实时行）。
// 🔴 整行可点：点该行**任意位置**都展开/收缩「展开原文」（用户 2026-10-23 要求），
//    不必精确点到箭头图标；展开块内部点选/复制文字不触发收起（stopPropagation）。
function DetailRow({ node, open, onToggle }) {
  const meta = node.type === 'tool'
    ? (<>
        <span className={node.ok ? 'ok' : 'bad'}>{node.ok ? '成功' : '失败'}</span>
        <span>{node.ms} ms</span>
        {node.count > 1 ? <span>×{node.count}</span> : null}
      </>)
    : (node.type === 'event'
      ? <span>{node.items.length} 条</span>
      : <span>{fmtBytes(node.len)}</span>)
  const body = node.type === 'tool'
    ? (node.ok ? preview(node.items[0].output, 120) : <span className="lt-err">{node.err}</span>)
    : (node.type === 'event' ? node.items.map((e) => e.text).join('  ·  ') : preview(node.text, 200))
  return (
    <div
      className={`lt-det${node.bad ? ' bad' : ''}${open ? ' open' : ''}`}
      onClick={onToggle}
      role="button"
      tabIndex={0}
      title={open ? '收起原文' : '展开原文'}
      onKeyDown={(e) => {
        if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); onToggle() }
      }}
    >
      <span className={`lt-ic lt-${node.type}`}><Icon name={node.icon} size={13} /></span>
      <span className="lt-name">{node.label}<i>{node.col}</i></span>
      <span className="lt-body" title={node.text || ''}>{body || <span className="lt-empty">{node.emptyText || '（空）'}</span>}</span>
      <span className="lt-meta">{meta}</span>
      <button
        className="lt-tg"
        onClick={(e) => { e.stopPropagation(); onToggle() }}
        title={open ? '收起' : '展开原文'}
      >
        <Icon name={open ? 'down' : 'chev'} size={12} />
      </button>
      {open ? <OpenBlock node={node} onClick={(e) => e.stopPropagation()} /> : null}
    </div>
  )
}

// 一轮的明细节点（错误/系统提示/输入上下文/压缩/思考/正文/章节 + 工具组 + 运行事件 + 实时行）。
// 参数：round = 轮次节点；withLive = 是否带实时行（子 Agent 轮没有实时行）。返回：节点数组。
function roundNodes(round, withLive = true) {
  const nodes = []
  for (const d of round.details) {
    // 压缩上下文**始终显示**（哪怕本轮没触发压缩）⇒ 用户在日志页永远看得见这一项
    //   在哪、对应哪一列（compressed_ctx）；没压过时正文给占位文案，不留空。
    // 错误项非空时标红（bad）⇒ 本轮异常一眼可见（LLM 调用失败 / 模型复读压缩摘要等）。
    if (d.type === 'compressed' || d.len > 0) nodes.push({ ...d, bad: d.type === 'error' })
  }
  for (const g of round.tools) {
    nodes.push({
      key: g.key, type: 'tool', label: g.name, col: 'toolcalls', icon: 'terminal',
      items: g.items, count: g.count, ok: g.ok, err: g.err, ms: g.ms, bad: !g.ok,
    })
  }
  if (round.events.length) {
    nodes.push({
      key: `ev_${round.key}`, type: 'event', label: '运行事件', col: 'oplogs', icon: 'clock',
      items: round.events, len: round.events.reduce((a, e) => a + e.text.length, 0), bad: false,
    })
  }
  if (withLive) {
    for (const l of round.live) {
      nodes.push({
        key: `lv_${l.key}`, type: 'live', label: '实时', col: 'uipc', icon: 'spin',
        text: l.content, len: (l.content || '').length, bad: l.status === 'error',
      })
    }
  }
  return nodes
}

// 一个轮次节点（永远展开：用户要求「直接全部展开，不需要收缩」）。
function RoundNode({ round, expanded, onExpand }) {
  const fails = round.tools.filter((g) => !g.ok).length
  const nodes = roundNodes(round)
  return (
    <div className="lt-round">
      <div className="lt-rhead">
        <span className={`lt-dot${fails ? ' bad' : ''}`} />
        <span className="lt-no">r{round.no}</span>
        {fails ? <span className="lt-fail">{fails} 次失败</span> : null}
        <span className="lt-tk">{fmtMs(round.latencyMs)}</span>
        <span className="lt-tk">{round.performtk ? `${round.performtk} tok/s` : ''}</span>
        <CtxBlock ctx={round.ctx} />
      </div>
      <div className="lt-rbody">
        {nodes.length === 0
          ? <div className="lt-empty">这一轮没有任何明细行</div>
          : nodes.map((n) => (
            <DetailRow key={n.key} node={n} open={inSet(expanded, n.key)} onToggle={() => onExpand(n.key)} />
          ))}
      </div>
      {round.subs && round.subs.length
        ? <SubAgentGroup subs={round.subs} expanded={expanded} onExpand={onExpand} />
        : null}
    </div>
  )
}

// 子 Agent 的一个轮次（srN）：轮号空间独立（与主会话的 rN 不是一个空间）+ 逐轮明细。
function SubRoundNode({ round, expanded, onExpand }) {
  const fails = round.tools.filter((g) => !g.ok).length
  const nodes = roundNodes(round, false)
  return (
    <div className="lt-sar">
      <div className="lt-sarh">
        <span className="lt-sarno">sr{round.no}</span>
        {fails ? <span className="lt-fail">{fails} 次失败</span> : null}
        <span className="lt-tk">{fmtMs(round.latencyMs)}</span>
        <span className="lt-tk">{round.performtk ? `${round.performtk} tok/s` : ''}</span>
        <CtxBlock ctx={round.ctx} />
      </div>
      <div className="lt-sarb">
        {nodes.length === 0
          ? <div className="lt-empty">这一轮没有任何明细行</div>
          : nodes.map((n) => (
            <DetailRow key={n.key} node={n} open={inSet(expanded, n.key)} onToggle={() => onExpand(n.key)} />
          ))}
      </div>
    </div>
  )
}

// 一个子 Agent 的卡片：头（编号/标题/状态/轮数/耗时）+ 任务书等明细 + 逐轮明细。
function SubAgentCard({ sa, expanded, onExpand }) {
  const tokens = sa.rounds.reduce((a, r) => a + (Number(r.usageTokens) || 0), 0)
  return (
    <div className={`lt-sa${sa.alert ? ' alert' : ''}`} id={`sa-${sa.subid}`}>
      <div className="lt-sah">
        <span className="lt-said">#{sa.subid}</span>
        <span className="lt-satitle" title={sa.title}>{sa.title || `子 Agent #${sa.subid}`}</span>
        {sa.status ? <span className={`lt-sast ${sa.status}`}>{sa.status}</span> : null}
        <span className="lt-sastat">{sa.rounds.length} 轮</span>
        {tokens > 0 ? <span className="lt-sastat">{fmtTokens(tokens)} tok</span> : null}
        <span className="lt-sastat">{fmtMs(sa.durationMs)}</span>
      </div>
      <div className="lt-sab">
        {sa.details.map((d) => (
          <DetailRow key={d.key} node={d} open={inSet(expanded, d.key)} onToggle={() => onExpand(d.key)} />
        ))}
        {sa.rounds.length === 0
          ? <div className="lt-empty">这个子 Agent 没有任何轮次行（库里确实没有它的 roundlist 行）</div>
          : sa.rounds.map((r) => (
            <SubRoundNode key={r.key} round={r} expanded={expanded} onExpand={onExpand} />
          ))}
      </div>
    </div>
  )
}

// 子 Agent 区块：挂在「派生它的那一轮」之下（层级树里一眼能看出哪一轮派生了谁）。
function SubAgentGroup({ subs, expanded, onExpand }) {
  return (
    <div className="lt-sas">
      <div className="lt-sash">
        <span className="lb">子 Agent</span>
        <span>本轮派生 {subs.length} 个</span>
        <span className="cnt">源：subagentlist · 关联键 = 父调度调用的 toolcall_id</span>
      </div>
      {subs.map((sa) => (
        <SubAgentCard key={sa.key} sa={sa} expanded={expanded} onExpand={onExpand} />
      ))}
    </div>
  )
}

// 压缩标签行（roundlist.rtype=1）：**一行居中文字 + 两边横杠**，默认折叠。
// 用户 2026-10-25 要求「不要过多的显示，要精简」⇒ 行面只放
// 「压缩上下文  25.6% -> 3.4%」；点开才看内部 LLM 的收发原文。
function CompressRow({ node, open, onToggle }) {
  return (
    <div
      className={`lt-compress${open ? ' open' : ''}`}
      onClick={onToggle}
      role="button"
      tabIndex={0}
      title={open ? '收起原文' : '展开原文'}
      onKeyDown={(e) => {
        if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); onToggle() }
      }}
    >
      <span className="lt-crule" />
      <span className="lt-clabel">{node.label}</span>
      <span className="lt-crule" />
      {open ? (
        <div className="lt-cbody" onClick={(e) => e.stopPropagation()}>
          <div className="lt-citem"><b>发给 LLM · system</b><pre>{node.system || '（空）'}</pre></div>
          <div className="lt-citem"><b>发给 LLM · user</b><pre>{node.user || '（空）'}</pre></div>
          <div className="lt-citem"><b>收到 · 摘要</b><pre>{node.content || '（空）'}</pre></div>
          {node.think ? <div className="lt-citem"><b>收到 · 思考</b><pre>{node.think}</pre></div> : null}
          <div className="lt-citem"><b>用量</b><pre>{node.usage || '（空）'}</pre></div>
        </div>
      ) : null}
    </div>
  )
}


// 消息头（标题 / 状态徽标 / 轮数与用量 / 每轮 ctx 占用）。
function MsgHead({ msg, tools, fails, status }) {
  return (
    <div className="lt-mhead">
      <span className="lt-mdot" />
      <div className="lt-minfo">
        <div className="lt-mtitle">
          {msg.question || msg.resultSummary || '（无提问）'}
          <span className="lt-badge">{msg.live ? '实时' : `M${msg.id}`}</span>
          {msg.live ? null : <span className="lt-badge">{status}</span>}
          {fails ? <span className="lt-badge bad">{fails} 次失败</span> : null}
        </div>
        <div className="lt-mmeta">
          {msg.model ? <span>模型 <b>{msg.model}</b></span> : null}
          <span><b>{msg.rounds.length}</b> 轮</span>
          <span><b>{tools}</b> 次工具调用</span>
          {msg.usageTokens ? <span>token <b>{fmtTokens(msg.usageTokens)}</b></span> : null}
          {msg.performtk ? <span><b>{msg.performtk}</b> tok/s</span> : null}
          {msg.fileChanges ? <span>文件变更 <b>{msg.fileChanges}</b></span> : null}
        </div>
      </div>
      <div className="lt-mspark">
        <span className="lt-cap">每轮 ctx 占用</span>
        <Spark rounds={msg.rounds} />
      </div>
    </div>
  )
}

// 一个消息节点（一次提问 / 一次运行；永远展开）。
function MsgNode({ msg, expanded, onExpand }) {
  const tools = msg.rounds.reduce((a, r) => a + r.tools.length, 0)
  const fails = msg.rounds.reduce((a, r) => a + r.tools.filter((g) => !g.ok).length, 0)
  const status = msg.runstatus === 2 ? '已完成' : (msg.runstatus === 1 ? '运行中' : '排队中')
  // 压缩标签行按轮号挂到所属轮次**之前**（压缩发生在那一轮发请求之前）。
  const compressOf = (no) => (msg.compress || []).find((c) => c.no === no)
  return (
    <div className={`lt-msg${msg.live ? ' live' : ''}`}>
        <MsgHead msg={msg} tools={tools} fails={fails} status={status} />
      <div className="lt-mbody">
        {msg.rounds.length === 0
          ? <div className="lt-empty">这条消息还没有轮次</div>
          : msg.rounds.map((r) => {
            const cp = compressOf(r.no)
            return (
              <React.Fragment key={r.key}>
                {cp ? (
                  <CompressRow
                    node={cp}
                    open={inSet(expanded, cp.key)}
                    onToggle={() => onExpand(cp.key)}
                  />
                ) : null}
                <RoundNode round={r} expanded={expanded} onExpand={onExpand} />
              </React.Fragment>
            )
          })}
      </div>
    </div>
  )
}

// 挂不上父调度调用的子 Agent（库里真实存在：被并发上限拒绝、0 轮）—— 单独一组，如实标注。
function OrphanGroup({ orphans, expanded, onExpand }) {
  if (!orphans || !orphans.length) return null
  return (
    <div className="lt-sas orphan">
      <div className="lt-sash">
        <span className="lb">未挂载的子 Agent</span>
        <span>{orphans.length} 个</span>
        <span className="cnt">源：subagentlist（subid 在库里，但找不到派生它的父调度调用）</span>
      </div>
      {orphans.map((sa) => (
        <SubAgentCard key={sa.key} sa={sa} expanded={expanded} onExpand={onExpand} />
      ))}
    </div>
  )
}

// 日志页的层级视图。expanded = 展开了原文的明细行 key 集合（唯一保留的展开态）。
export default function LogTree({ tree, expanded, onExpand }) {
  const msgs = (tree && tree.messages) || []
  const orphans = (tree && tree.orphans) || []
  if (!msgs.length) {
    return <div className="rempty">这个会话还没有库里的历史（日志页只显示本次运行的实时行）</div>
  }
  return (
    <div className="lt">
      {msgs.map((m) => (
        <MsgNode key={m.key} msg={m} expanded={expanded} onExpand={onExpand} />
      ))}
      <OrphanGroup orphans={orphans} expanded={expanded} onExpand={onExpand} />
    </div>
  )
}
