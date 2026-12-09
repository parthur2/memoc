// Conv.jsx — Z3L Conv（Z3 左侧）
// 带：Z3L。类名取设计稿 .conv / .scroll / .wrap / .msg / .mav / .mb / .mw /
// 消息/轮次的**渲染**已抽到公共组件 components/shared/ConvTimeline.jsx（主会话与子 Agent 共用）。
import { useEffect, useLayoutEffect, useMemo, useRef, useState, useCallback } from 'react'
import { Icon } from '../shared/icons'
import { groupCardsByRound, coveredRounds, partitionOrphanCards, ownerIndexOfRound } from '../../../lib/roundBlocks'
import { subTimelineOf } from '../../../lib/subAgents'
import { metricsOf, isAtBottom, shouldFollow, shouldShowJump } from '../../../lib/convScroll'
import ConvTimeline, { Message } from '../../shared/ConvTimeline'
import VirtualMsgList, { VIRTUAL_MIN } from '../../shared/VirtualMsgList'
import ErrorBoundary from '../../shared/ErrorBoundary'
import ConvHistory from './ConvHistory'
function AskCard({ onContinue, onDrop }) {
  return (
    <div className="askcard">
      <div className="q">你主动中断了本轮任务。是否<b>【继续】</b>执行当前会话？</div>
      <div className="rowa">
        <button className="go" onClick={onContinue}>继续</button>
        <button onClick={onDrop}>放弃本轮</button>
      </div>
    </div>
  )
}
  // 工具卡按轮分组（对话区「每个 round 一个段落」）：每张卡回到它发生的那一轮。
function useConvData(messages, feed, hasMore) {
  const cardsByRound = useMemo(() => groupCardsByRound(feed), [feed])
  // 各消息轮块覆盖到的轮号 ⇒ 剩下的卡分两类（口径真源 = lib/roundBlocks.js 的 partitionOrphanCards）：
  //   · older   —— 轮号小于已加载轮块的最小轮号 ⇒ 属于尚未加载的更早分页（历史分页窗口外）；
  //   · missing —— 轮号落在已加载范围内、只是轮块没建出来 ⇒ 就地补轮块。
  // 🔴 hasMore 参与判档：hasMore=false（所有消息都已加载）⇒ 没被覆盖的轮只能是「轮次行缺失」
  //    （roundlist 的轮次行轮末才建，工具行轮内就落）⇒ 一律就地补块。
  const covered = useMemo(() => coveredRounds(messages), [messages])
  const { older: olderCards, missing: missingCards } = useMemo(
    () => partitionOrphanCards(feed, covered, hasMore), [feed, covered, hasMore])
  // 「轮块缺失」的工具行 ⇒ 就地补轮块（挂到时间序上最贴近的那条消息下）。
  // 🔴 用户 2026-10-25 报障：收口被打断后 covered 落后于 feed ⇒ 晚到的轮次全被当成孤儿
  //    ⇒ 界面与 roundlist 对不上。这里就地补 ⇒ 自愈。
  const missingByOwner = useMemo(() => {
    const map = new Map()
    for (const [round, rows] of groupCardsByRound(missingCards)) {
      // 下标 -1 = 找不到归属消息（理论上不会发生：missing 非空 ⇒ 必有消息带轮块）⇒ 兜底挂末尾。
      const idx = ownerIndexOfRound(messages, round)
      const key = idx < 0 ? -1 : idx
      if (!map.has(key)) map.set(key, [])
      map.get(key).push({ round, cards: rows })
    }
    return map
  }, [messages, missingCards])
  // 轮块机制是否生效：有消息带 rounds ⇒ 工具卡能挂到各轮。
  // 🔴 2026-10-25 用户要求：**不再渲染「更早轮次」孤儿块**（那坨卡曾被误当成「跟库对不上」）。
  //    工具卡只有两个去处：① 落在自己的轮块里（covered）；② 轮块缺失就地补块（missing）。
  //    属于**尚未加载**的更早分页（older）不进对话区 —— 加载对应消息后自动归位。
  const hasRoundBlocks = covered.size > 0
  const orphanNotice = hasRoundBlocks && hasMore && olderCards.length > 0
    ? `还有 ${olderCards.length} 个工具调用在尚未加载的历史里，向上滚动加载后自动归位`
    : ''
  const hasNothing = messages.length === 0
  return { cardsByRound, missingByOwner, orphanNotice, hasNothing }
}

// 滚到底（smooth = 平滑滚动；false = 瞬时跟随）。
function scrollToBottomOf(el, smooth) {
  if (el) el.scrollTo({ top: el.scrollHeight, behavior: smooth ? 'smooth' : 'auto' })
}

// 滚动同步：每次渲染后跑一次（渲染后 DOM 才是新的 ⇒ 高度量得准；绘制前滚 ⇒ 不闪）。
// 判据是**内容高度**不是消息条数 —— 流式增量只把内容加高、不加条数（按条数判 ⇒ 永远不跟随）。
// distBefore = 增长**前**的离底距离：用上一次记录的高度算 ⇒ 顶部插入（翻页）不会误跟随。
function syncConvScroll(scrollRef, atBottomRef, heightRef, setShowJump) {
  const el = scrollRef.current
  if (!el) return
  const height = el.scrollHeight
  const prevHeight = heightRef.current
  heightRef.current = height
  const distBefore = prevHeight - el.scrollTop - el.clientHeight
  if (shouldFollow({ heightGrew: height > prevHeight, atBottom: atBottomRef.current, distBefore })) {
    scrollToBottomOf(el, false)
  }
  const m = metricsOf(el)
  atBottomRef.current = isAtBottom(m)
  setShowJump(shouldShowJump({ atBottom: atBottomRef.current, scrollHeight: m.scrollHeight, clientHeight: m.clientHeight }))
}

function useConvScroll(messages, virtualized) {
  // ---- 滚动控制（v1.15.8）----
  //   ① 底部跟随：内容变高（新消息 / 流式 delta / 工具卡）且用户本来就在底部 → 自动滚到底；
  //   ② 顶部翻页：滚到顶 → 触发 onLoadOlder；更早内容插入后**保持视觉位置**（不跳变）；
  //   ③ 「到底」按钮：离开底部时浮现，点击回底部。
  const scrollRef = useRef(null)
  // 用户是否在底部附近（阈值 BOTTOM_EPS）
  const atBottomRef = useRef(true)
  // 在途翻页的 {prevHeight, prevTop}（保持视觉位置用）
  const prependRef = useRef(null)
  // 上一次测到的内容高度（判定「内容变高」）
  const heightRef = useRef(0)
  const [showJump, setShowJump] = useState(false)
  const scrollToBottom = (smooth) => scrollToBottomOf(scrollRef.current, smooth)
  // 每次渲染后同步一次（无依赖数组 = 内容一变就同步，流式增量也算）。
  useLayoutEffect(() => {
    syncConvScroll(scrollRef, atBottomRef, heightRef, setShowJump)
  })
  // 消息数组变化：向上翻页插入时校正 scrollTop（保住视觉位置，不跳变）。
  // 🔴 虚拟化时**不做**这个校正：虚拟列表自己按锚点（视口首条）校正 ⇒ 两边都校正会叠加。
  useEffect(() => {
    const el = scrollRef.current
    if (!el || !prependRef.current) return
    const { prevHeight, prevTop } = prependRef.current
    prependRef.current = null
    if (virtualized) return
    el.scrollTop = prevTop + (el.scrollHeight - prevHeight)
  }, [messages, virtualized])
  return { scrollRef, atBottomRef, prependRef, showJump, setShowJump, scrollToBottom }
}

// 视口顶部第一条露出来的消息 = 「当前所在」。
// 🔴 只看**用户发送**的消息（索引条只列 user 行）⇒ 高亮才对得上条里的刻度。
function currentKeyOf(el) {
  const nodes = el.querySelectorAll('[data-msg-key][data-msg-role="user"]')
  const top = el.getBoundingClientRect().top
  for (let i = 0; i < nodes.length; i++) {
    if (nodes[i].getBoundingClientRect().bottom > top + 8) {
      return nodes[i].getAttribute('data-msg-key') || ''
    }
  }
  return ''
}

function useConvIndex(scrollRef, setShowJump, atBottomRef, prependRef, hasMore, loadingOlder,
                     onLoadOlder, virtualized, onVirtualJump) {
  // 左缘「对话历史」索引条：当前视口所在的那条消息（用它的 key 标色）。
  const [activeKey, setActiveKey] = useState('')
  const activeKeyRef = useRef('')
  // 点击索引条上的标签 ⇒ 滚到那条消息 + 闪一下（提示落点）。
  const jumpToMessage = (key) => {
    const el = scrollRef.current
    if (!el) return
    const node = el.querySelector(`[data-msg-key="${key}"]`)
    if (!node) {
      // 🔴 虚拟化：目标消息可能没挂载（DOM 里只有视口附近那几条）⇒ 让虚拟列表把它滚进来。
      if (onVirtualJump) onVirtualJump(key)
      return
    }
    node.scrollIntoView({ behavior: 'smooth', block: 'start' })
    node.classList.add('msg-flash')
    setTimeout(() => node.classList.remove('msg-flash'), 1600)
  }

  const handleScroll = () => {
    const el = scrollRef.current
    if (!el) return
    const m = metricsOf(el)
    atBottomRef.current = isAtBottom(m)
    setShowJump(shouldShowJump({ atBottom: atBottomRef.current, scrollHeight: m.scrollHeight, clientHeight: m.clientHeight }))
    const key = currentKeyOf(el)
    if (key !== activeKeyRef.current) {
      activeKeyRef.current = key
      setActiveKey(key)
    }
    // 到顶且还有更早的 → 翻页。prependingRef 先记账（等 messages 变化后校正 scrollTop）。
    // 🔴 虚拟化时不用记账：虚拟列表自己按锚点校正位置（两处都校正会叠加）。
    if (el.scrollTop <= 0 && hasMore && !loadingOlder && typeof onLoadOlder === 'function') {
      if (!virtualized) prependRef.current = { prevHeight: el.scrollHeight, prevTop: el.scrollTop }
      onLoadOlder()
    }
  }
  return { activeKey, jumpToMessage, handleScroll }
}

// 对话区的滚动容器：加载提示 / 孤儿提示 / 消息列表 / 收尾块。
function ConvScroll(props) {
  const { ctx } = props
  return (
    <div className="scroll" ref={ctx.scrollRef} onScroll={ctx.handleScroll}>
      <div className="wrap">
        <ConvList ctx={ctx} />
        <ConvOrphanTail ctx={ctx} />
        <ConvStatus ctx={ctx} />
      </div>
    </div>
  )
}

// 选中了某个**子 Agent** ⇒ 对话区改成显示它的对话记录（复用 bare 模式 ⇒ 与主会话逐字同源）。
function SubAgentBody(props) {
  const { ctx } = props
  const sa = ctx.subAgents ? ctx.subAgents[ctx.selAgent] : null
  if (!sa) {
    return (
      <div className="rempty">
        <div className="ic"><Icon name="msg" size={14} /></div>
        该子 Agent 暂无对话记录。
      </div>
    )
  }
  const tl = subTimelineOf(sa)
  if (!tl.messages.length) {
    return (
      <div className="rempty">
        <div className="ic"><Icon name="spin" size={14} /></div>
        {sa.title || `子 Agent #${sa.subid}`} 正在运行…
      </div>
    )
  }
  return (
    <ConvTimeline
      messages={tl.messages}
      cards={tl.cards}
      diffs={ctx.diffs}
      agentName={sa.title || `子 Agent #${sa.subid}`}
      subAgents={ctx.subAgents}
      expandAll={ctx.expandAll}
      onExpandAll={ctx.onExpandAll}
      bare
    />
  )
}

// 虚拟化模式下的一条消息（与 ConvTimeline 内部逐字同源 ⇒ 排版不漂）。
function renderOneMessage(ctx, m, i) {
  return (
    <Message
      key={m.id}
      m={m}
      agentName={ctx.agentName}
      round={ctx.round}
      cards={ctx.cardsByRound}
      diffs={ctx.diffs}
      extraBlocks={ctx.missingByOwner.get(i) || null}
      subAgents={ctx.subAgents}
      expandAll={ctx.expandAll}
      onExpandAll={ctx.onExpandAll}
    />
  )
}

// 空态：没有消息时的提示（慢路径拉历史在途 ⇒ 转圈 + 「正在读历史…」）。
function ConvEmpty({ ctx }) {
  const loading = !!ctx.loadingHistory
  return (
    <div className="rempty">
      <div className={loading ? 'ic spin' : 'ic'}>
        <Icon name={loading ? 'spin' : 'msg'} size={14} />
      </div>
      {loading
        ? '正在读这个会话的历史…'
        : <>还没有消息。<br />在下面输入框里描述任务，Enter 发送。</>}
    </div>
  )
}

// 消息列表（空态提示 / 逐条消息）。
function ConvList(props) {
  const { ctx } = props
  if (ctx.selAgent && ctx.selAgent !== 'main') {
    return (
      <>
        <SubAgentBody ctx={ctx} />
      </>
    )
  }
  return (
    <>
      {ctx.hasMore || ctx.loadingOlder ? (
        <div className="loadmore" aria-live="polite">
          {ctx.loadingOlder ? '加载中…' : '↑ 滚动加载更早消息'}
        </div>
      ) : null}
      {ctx.orphanNotice ? (
        <div className="loadmore" aria-live="polite">{ctx.orphanNotice}</div>
      ) : null}
      {ctx.hasNothing ? (
        <ConvEmpty ctx={ctx} />
      ) : (ctx.virtualized ? (
        <VirtualMsgList
          items={ctx.messages}
          scrollRef={ctx.scrollRef}
          onApi={ctx.setVirtualApi}
          renderItem={(m, i) => renderOneMessage(ctx, m, i)}
        />
      ) : (
        <ConvTimeline
          messages={ctx.messages}
          cards={ctx.cardsByRound}
          diffs={ctx.diffs}
          agentName={ctx.agentName}
          round={ctx.round}
          subAgents={ctx.subAgents}
          expandAll={ctx.expandAll}
          onExpandAll={ctx.onExpandAll}
          extraBlocks={ctx.missingByOwner}
        />
      ))}
    </>
  )
}

// 找不到归属消息的轮块（兜底挂末尾）。
function ConvOrphanTail(props) {
  const { ctx } = props
  const tail = ctx.missingByOwner.get(-1)
  if (!tail?.length) return null
  return (
    <ConvTimeline
      messages={[]}
      cards={new Map()}
      diffs={ctx.diffs}
      subAgents={ctx.subAgents}
      expandAll={ctx.expandAll}
      onExpandAll={ctx.onExpandAll}
      extraBlocks={new Map([[0, tail]])}
    />
  )
}

// 收尾块：中断确认卡 + 压缩提示。
function ConvStatus(props) {
  const { ctx } = props
  return (
    <>
      {!ctx.busy && ctx.interrupted ? <AskCard onContinue={ctx.onContinue} onDrop={ctx.onDrop} /> : null}
      {ctx.compressing ? (
        <div className="compress-tip" role="status" aria-live="polite">
          <Icon name="spin" size={13} />
          <span className="compress-txt">{ctx.compressLabel || '正在压缩上下文'}..</span>
        </div>
      ) : null}
    </>
  )
}
// 悬浮的「跳到最新消息」按钮（只在离开底部时出现；点它回到底部）。
function ConvJump({ onJump }) {
  return (
    <button
      className="jumpdown"
      onClick={onJump}
      title="跳到最新消息"
      aria-label="滚动到底部"
    >
      <Icon name="down" size={14} />
    </button>
  )
}
export default function Conv({
  messages = [], feed = [], diffs = null, busy, agentName, round, interrupted, onContinue, onDrop,
  hasMore = false, loadingOlder = false, onLoadOlder, loadingHistory = false,
  compressing = false, compressLabel = '',
  subAgents = null, expandAll = false, onExpandAll = null,
  selAgent = 'main',
}) {
  const d = useConvData(messages, feed, hasMore)
  // 消息条数无上限 ⇒ 长会话走**虚拟列表**（只挂视口附近的一段）；短会话走老路（零回归）。
  const virtualized = messages.length > VIRTUAL_MIN
  const sc = useConvScroll(messages, virtualized)
  // 虚拟列表对外接口（索引条「跳到某条消息」用；虚拟化后目标可能没挂载）。
  const virtualApiRef = useRef(null)
  const setVirtualApi = useCallback((api) => { virtualApiRef.current = api }, [])
  const jumpVirtual = useCallback((key) => {
    const api = virtualApiRef.current
    if (api && api.scrollToId) api.scrollToId(key)
  }, [])
  const ix = useConvIndex(sc.scrollRef, sc.setShowJump, sc.atBottomRef, sc.prependRef,
    hasMore, loadingOlder, onLoadOlder, virtualized, jumpVirtual)
  const { activeKey, jumpToMessage } = ix
  const ctx = {
    ...d, ...sc, ...ix,
    messages, diffs, busy, agentName, round, interrupted, onContinue, onDrop,
    hasMore, loadingOlder, compressing, compressLabel,
    loadingHistory,
    subAgents, expandAll, onExpandAll,
    // ★ 当前显示哪个 Agent（'main' 或某个 subid）⇒ 右上角工具栏切换。
    selAgent,
    virtualized, setVirtualApi,
  }
  return (
    <div className="conv" aria-label="Z3L Conv">
      {/* 🔴 会话区错误边界：对话渲染炸了只降级这一块（TraceBar / Composer 仍在），
          切主/子 Agent（resetKey 变）自动恢复。正常路径不产生任何额外 DOM。 */}
      <ErrorBoundary label="对话区" resetKey={selAgent}>
        {/* 左缘「对话历史」索引条：常驻 25px，列出每条消息的标签；点击 ⇒ 滚到那条消息。 */}
        <ConvHistory messages={messages} activeKey={activeKey} onJump={jumpToMessage} />
        {sc.showJump ? <ConvJump onJump={() => sc.scrollToBottom(true)} /> : null}
        <ConvScroll ctx={ctx} />
      </ErrorBoundary>
    </div>
  )
}

//      .askcard 段。
// 内容（v1.16.0 起）：用户/助手消息（正文走 **Markdown** 渲染）+ **工具卡片**
//      （col/ToolCard.jsx，样式真源 = doc/mockups/toolcard-showcase.html）。
//      旧的一行工具摘要（.tsum）已**彻底删除**：信息量太少（只有 description + 工具名 + ✓），
//      参数/输出/逐行 diff 都看不到。原「任务步骤卡」在右侧辅助区（aside/StepFeed.jsx）。
//
// 数据真源：
//   · 消息      —— messagelist 表
//   · 工具摘要  —— ui_event.h 的 tool 事件，desc 段
//
// 🔴 **每个 round 一个段落**（2026-10-21）：一条助手消息 = 一次提问的**全部执行轮**，
//    工具调用却是**逐轮**发生的 ⇒ 工具卡必须回到它发生的那一轮，
//    否则整段会话的 .tc 卡片全堆在最后一条助手消息下面（老行为，用户投诉点）。
//    两条链路的「轮」是**同一套键 = 会话累计轮号**（会话内 roundlist 行序，1 起）：
//      · 实时 —— uipc 的 content / reasoning / tool 事件都带 r（= ctx.round_id，
//        见 agent/product/core/core.cpp：round_base + current_round）；
//      · 历史 —— 后端 load_session_history 回包带 rounds[]，round 由 roundlist 行
//        在会话内的序号算出（**不是** roundlist.id —— 那是项目内全局自增 PK，
//        与 toolcalls.roundid 不同源，见 midware_storage_message.cpp）。
//    消息没有 rounds[]（老数据 / 后端回退口径）⇒ 回落老渲染（整条正文一段）。
//
// 正文里的 `<section …>…</section>` 协议块（tp=tasksteps 等）**渲染时整体隐去**（v1.15.1 需求 3）：
//   落库仍是原文（messagelist.tasksteps），只在气泡里不显示 —— 见 lib/sectionParse.stripSections。
//
// in-flight 步骤名：协议在步骤**结束时**才发 tool 事件 ⇒ 运行中那一行只能写
//   「正在执行…」而不写步骤名（该行在 StepFeed 里）。
//
// 思考折叠：设计稿 §5.2 要求「思考显示但默认折叠」。reasoning 事件的内容由
//   App 附到同一条助手消息的 `m.reasoning`（sessions.js 的 appendReasoning），本组件用
//   ThinkingBlock 渲染成**默认折叠、可点击展开**的块。空 reasoning = 本轮没有思考 ⇒ 不渲染。
