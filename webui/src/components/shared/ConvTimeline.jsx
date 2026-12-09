// shared/ConvTimeline.jsx —— 对话消息/轮次的**公共渲染组件**（主会话与子 Agent 共用同一份）
// 抽出来的理由：子 Agent 的对话要递归渲染进调度工具卡里 ⇒ 两处必须**逐字同源**，
// 否则主会话与子 Agent 的排版/折叠/工具卡行为会漂移。
import { memo, useEffect, useLayoutEffect, useRef, useState } from 'react'
import { Icon } from '../zone/shared/icons'
import { splitToolCalls, toolBlockTitle } from '../../lib/toolCallText'
import { stripSections } from '../../lib/sectionParse'
import { initTicker, tickerAppend, tickerReset, tickerReplay, tickerShown } from '../../lib/thinkTicker'
import Markdown from '../zone/shared/Markdown'
import ToolCard from '../zone/col/ToolCard'
import RoundCtx from '../zone/col/RoundCtx'
import LongText from './LongText'
import { subTimelineOf, subStatOf, subsOfCard } from '../../lib/subAgents'
import { fmtCount } from '../../lib/logclassify'
import { textOf } from '../../lib/chunkText'
import { useMemGuard } from '../../lib/memGuard'

// 折叠态思考块的头部预览长度（全文进 DOM 会撑爆渲染进程：单条思考可达 137KB）。
const THINK_PREVIEW_MAX = 240
// 一条消息直接渲染的轮数上限（更早的轮次折叠成占位，点击才渲染 ⇒ DOM 规模与会话长度解耦）。
const ROUND_WINDOW = 12
// 内存高水位时的轮次窗口（进一步收窄 ⇒ 渲染进程立刻轻下来）。
const ROUND_WINDOW_DEGRADED = 3

// 思考内容预览：只取开头一小段（其余内容在展开时才挂载）。
function previewOf(t) {
  const s = typeof t === 'string' ? t : ''
  return s.length > THINK_PREVIEW_MAX ? s.slice(0, THINK_PREVIEW_MAX) + '…' : s
}

// 思考块的跑马灯窗口（纯逻辑在 lib/thinkTicker.js；「行尾满」由 DOM 量）。
function useThinkTicker(text, live) {
  const [shown, setShown] = useState('')
  const tickRef = useRef(initTicker())
  const prevLenRef = useRef(0)
  const lineRef = useRef(null)
  const runRef = useRef(null)
  useLayoutEffect(() => {
    const t = typeof text === 'string' ? text : ''
    if (!live) {
      if (prevLenRef.current === 0) setShown(previewOf(t))
      prevLenRef.current = t.length
      return
    }
    const delta = t.length - prevLenRef.current
    prevLenRef.current = t.length
    if (delta > 0) {
      tickRef.current = tickerAppend(tickRef.current, delta)
      setShown(tickerShown(tickRef.current, t))
    } else if (delta < 0) {
      tickRef.current = tickerReplay(t.length)
      setShown(t)
    }
  }, [text, live])
  useLayoutEffect(() => {
    const run = runRef.current
    const line = lineRef.current
    if (!run || !line) return
    if (!live) {
      const over = run.scrollWidth - line.clientWidth
      run.style.transform = over > 0 ? `translateX(${-over}px)` : ''
      return
    }
    run.style.transform = ''
    if (run.scrollWidth > line.clientWidth + 1) {
      tickRef.current = tickerReset(tickRef.current)
      setShown('')
    }
  }, [shown, live, text])
  return { shown, lineRef, runRef }
}

// 思考块：显示但默认折叠，点标题展开全文。
export function ThinkingBlock(props) {
  const { text, live = false } = props
  const [open, setOpen] = useState(false)
  const { high } = useMemGuard()
  const { shown, lineRef, runRef } = useThinkTicker(text, live)
  // 渲染进程内存高水位 ⇒ 收起展开的思考（137KB 一条的全文是内存大头）。
  useEffect(() => {
    if (high) setOpen(false)
  }, [high])
  if (!text) return null
  return (
    <div className={`think${open ? ' open' : ''}`}>
      <button
        className="think-h"
        onClick={() => setOpen((v) => !v)}
        aria-expanded={open}
        title={open ? '收起思考' : '展开思考'}
      >
        <span className={`think-ic${live ? ' live' : ''}`}>
          <Icon name={live ? 'spin' : 'brain'} size={13} />
        </span>
        <span className="think-l" ref={lineRef}>
          <span className="think-run" ref={runRef}>{shown}</span>
        </span>
      </button>
      {open ? (
        <div className="think-b">
          <LongText text={text} className="think-txt" anchor={live ? 'tail' : 'head'} />
        </div>
      ) : null}
    </div>
  )
}

// 工具调用折叠块：正文里的 <tool_call> 协议 XML，默认折叠。
export function ToolCallBlock({ text, names }) {
  const [open, setOpen] = useState(false)
  const { high } = useMemGuard()
  // 渲染进程内存高水位 ⇒ 收起展开的工具原文。
  useEffect(() => {
    if (high) setOpen(false)
  }, [high])
  return (
    <div className={`toolblk${open ? ' open' : ''}`}>
      <button
        className="toolblk-h"
        onClick={() => setOpen((v) => !v)}
        aria-expanded={open}
        title={open ? '收起工具调用原文' : '展开工具调用原文'}
      >
        <Icon name="terminal" size={13} />
        <span className="toolblk-t">{toolBlockTitle(names)}</span>
        <span className="toolblk-c">{open ? '收起' : '展开'}</span>
      </button>
      {open ? (
        <div className="toolblk-b">
          <LongText text={text} className="toolblk-txt" />
        </div>
      ) : null}
    </div>
  )
}

// 一个执行轮 = 一个段落（.rblk）：该轮思考 + 该轮正文 + 该轮的工具卡。
// 🔴 React.memo：流式期间每来一条 delta，整条消息都会重渲染 ⇒ 没有 memo 的话
//    **每个渲染中的轮次**都会重跑 splitToolCalls / stripSections / Markdown 解析
//    ⇒ O(轮数 × delta 数) 的重复工作（= 二次复杂度）。
//    memo 之后：只有正文真的变了的那一轮会重渲染，其余轮次整块跳过。
export const RoundBlock = memo(function RoundBlock(props) {
  const { blk, cards, diffs, subAgents, expandAll, onExpandAll } = props
  const segs = splitToolCalls(stripSections(textOf(blk.text)))
  const hasText = segs.some((s) => s.kind === 'text' && s.text.trim())
  const think = textOf(blk.reasoning)
  const rows = cards || []
  const insert = textOf(blk.insertMsg)
  if (!hasText && !rows.length && !think.trim() && !insert.trim()) return null
  return (
    <div className="rblk">
      <div className="rblk-h">
        <RoundCtx usage={blk.usage} round={blk.round} />
      </div>
      {insert.trim() ? (
        <div className="rins">
          <span className="rins-tag">插入</span>
          <div className="rins-b"><Markdown text={insert} /></div>
        </div>
      ) : null}
      {think ? <ThinkingBlock text={think} live={!!blk.live} /> : null}
      {segs.map((seg, i) => (
        seg.kind === 'tool'
          ? <ToolCallBlock key={`tc${i}`} text={seg.text} names={seg.names} />
          : (hasText && seg.text.trim() ? <Markdown key={`t${i}`} text={seg.text} /> : null)))}
      {rows.map((r) => {
        // 🔴 按**数据**取（这张卡上有没有挂着子 Agent），不按工具的 spawns_subagent 标志：
        //    标志只说「这工具会不会派生」，不说「这张卡上挂了谁」⇒ 按标志取会漏。
        const subs = subsOfCard(subAgents, r)
        return (
          <ToolCard
            key={r.key}
            row={r}
            diff={diffs ? diffs[`${r.round}-${r.step}`] : null}
            subNode={subs.length ? <SubAgentTimeline subs={subs} /> : null}
            subs={subs}
            expandAll={expandAll}
            onExpandAll={onExpandAll}
          />
        )
      })}
    </div>
  )
})

// 子 Agent 的对话：递归调用本组件（主会话与子 Agent 逐字同源）。
// 每个子 Agent 的头单独显示自己的三枚徽标（轮数 / 合计 token / 输出速度）。
export function SubAgentTimeline({ subs }) {
  return (
    <div className="tc-subs">
      {subs.map((sa) => {
        const tl = subTimelineOf(sa)
        const stat = subStatOf([sa])
        const head = (
          <div className="tc-sub-head">
            <span className="tc-sub-title">{sa.title || `子 Agent #${sa.subid}`}</span>
            {stat.rounds > 0 ? <span className="tc-rounds">(r{stat.rounds})</span> : null}
            {stat.tokens > 0 ? <span className="tc-tokens">{fmtCount(stat.tokens)} tok</span> : null}
            {stat.tps > 0 ? <span className="tc-tps">{stat.tps.toFixed(1)} tok/s</span> : null}
            {sa.status ? <span className="tc-sub-status">{sa.status}</span> : null}
          </div>
        )
        if (!tl.messages.length) {
          return (
            <div key={sa.subid} className="tc-sub">
              {head}
              <div className="tc-sub-empty">运行中…</div>
            </div>
          )
        }
        return (
          <div key={sa.subid} className="tc-sub">
            {head}
            <ConvTimeline messages={tl.messages} cards={tl.cards} agentName={sa.title} bare />
          </div>
        )
      })}
    </div>
  )
}

// 老口径（消息没有 rounds[]）：整条正文一段 + 思考块 + 协议工具调用块。
function PlainBody({ m, isUser, segs, hasText }) {
  return (
    <>
      {!isUser ? <ThinkingBlock text={textOf(m.reasoning)} /> : null}
      {segs.map((seg, i) => (
        seg.kind === 'tool'
          ? <ToolCallBlock key={`tc${i}`} text={seg.text} names={seg.names} />
          : (hasText && seg.text.trim() ? <Markdown key={`t${i}`} text={seg.text} /> : null)))}
    </>
  )
}

// 追加的轮次块（键前缀 x 与主轮次区分；内容由调用方给）。
function ExtraRounds({ extraBlocks, diffs, subAgents, expandAll, onExpandAll }) {
  if (!extraBlocks?.length) return null
  return extraBlocks.map((b) => (
    <RoundBlock
      key={`xr${b.round}`}
      blk={{ round: b.round, text: '', reasoning: '', live: false }}
      cards={b.cards}
      diffs={diffs}
      subAgents={subAgents}
      expandAll={expandAll}
      onExpandAll={onExpandAll}
    />
  ))
}

// 一条消息的轮次块：只渲染最近 N 轮，更早的轮次折叠成占位（点击才渲染）。
function MessageRounds(props) {
  const { blocks, cards, diffs, subAgents, expandAll, onExpandAll } = props
  const [all, setAll] = useState(false)
  const { high } = useMemGuard()
  // 内存高水位 ⇒ 窗口收窄到 3 轮，并收回「展开更早轮次」。
  useEffect(() => {
    if (high) setAll(false)
  }, [high])
  const win = high ? ROUND_WINDOW_DEGRADED : ROUND_WINDOW
  const hidden = !all && blocks.length > win ? blocks.length - win : 0
  const shown = hidden > 0 ? blocks.slice(blocks.length - win) : blocks
  return (
    <>
      {hidden > 0 ? (
        <button type="button" className="rblk-more" onClick={() => setAll(true)}>
          展开更早 {hidden} 轮
        </button>
      ) : null}
      {shown.map((b) => (
        <RoundBlock
          key={`r${b.round}`}
          blk={b}
          cards={cards?.get(b.round)}
          diffs={diffs}
          subAgents={subAgents}
          expandAll={expandAll}
          onExpandAll={onExpandAll}
        />
      ))}
      {all && blocks.length > win ? (
        <button type="button" className="rblk-more" onClick={() => setAll(false)}>
          收起更早 {blocks.length - win} 轮
        </button>
      ) : null}
    </>
  )
}

// 一条消息的正文部分（消息头 + 轮块 + 追加轮块）。
// 🔴 单独成组件：`bare` 模式（子 Agent）只要这一段，不要 .msg 外壳与 .mav 头像 ⇒ 少两层嵌套。
function MessageBody(props) {
  const { m, isUser, agentName, round, cards, diffs, extraBlocks, subAgents, expandAll, onExpandAll } = props
  const blocks = Array.isArray(m.rounds) ? m.rounds : []
  const hasBlocks = blocks.length > 0
  const segs = hasBlocks ? [] : splitToolCalls(stripSections(textOf(m.content)))
  const hasText = segs.some((s) => s.kind === 'text' && s.text.trim())
  const label = hasBlocks
    ? (blocks.length === 1 ? `r${blocks[0].round}` : `r${blocks[0].round}-r${blocks[blocks.length - 1].round}`)
    : (round ? `r${round}` : '')
  return (
    <div className="mb">
      <div className="mw">
        {isUser ? '你' : (agentName || '助手')}
        <span className="t">{m.time}{!isUser && label ? ` · ${label}` : ''}</span>
      </div>
      {hasBlocks ? (
        <MessageRounds
          blocks={blocks}
          cards={cards}
          diffs={diffs}
          subAgents={subAgents}
          expandAll={expandAll}
          onExpandAll={onExpandAll}
        />
      ) : (
        <PlainBody m={m} isUser={isUser} segs={segs} hasText={hasText} />
      )}
      <ExtraRounds
        extraBlocks={extraBlocks}
        diffs={diffs}
        subAgents={subAgents}
        expandAll={expandAll}
        onExpandAll={onExpandAll}
      />
    </div>
  )
}

// 一条消息：bare ⇒ 只要正文（.mb）；否则整条（.msg 外壳 + 头像 + 正文）。
export function Message(props) {
  const { m, bare } = props
  const isUser = m.role === 'user'
  if (bare) return <MessageBody {...props} isUser={isUser} />
  return (
    <div className="msg" data-msg-key={m.id} data-msg-role={m.role}>
      <div className={`mav ${isUser ? 'u' : 'a'}`}>{isUser ? '你' : (props.agentName || 'm').slice(0, 1)}</div>
      <MessageBody {...props} isUser={isUser} />
    </div>
  )
}

// 公共渲染入口：喂「消息 + 按轮分组的工具卡」⇒ 出对话流。
// 主会话与子 Agent 的对话都走这里（子 Agent 的卡片里可再递归调用本组件）。
export default function ConvTimeline({
  messages = [],
  cards = new Map(),
  diffs = null,
  agentName = null,
  round = 0,
  subAgents = null,
  expandAll = false,
  onExpandAll = null,
  extraBlocks = null,
  bare = false,
}) {
  const msgs = Array.isArray(messages) ? messages : []
  const extras = extraBlocks instanceof Map ? extraBlocks : new Map()
  const tail = extras.get(-1)
  return (
    <>
      {msgs.map((m, i) => (
        <Message
          key={m.id}
          m={m}
          agentName={agentName}
          round={round}
          cards={cards}
          diffs={diffs}
          extraBlocks={extras.get(i) || null}
          subAgents={subAgents}
          expandAll={expandAll}
          onExpandAll={onExpandAll}
          bare={bare}
        />
      ))}
      {tail?.length ? (
        tail.map((b) => (
          <RoundBlock
            key={`um${b.round}`}
            blk={{ round: b.round, text: '', reasoning: '', live: false }}
            cards={b.cards}
            diffs={diffs}
            subAgents={subAgents}
            expandAll={expandAll}
            onExpandAll={onExpandAll}
          />
        ))
      ) : null}
    </>
  )
}
