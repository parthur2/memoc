// SkillSettings.jsx —— 设置对话框的「技能」页（商店 / 已安装 两个页签 + 技能卡片网格）。
// 已装技能 = memoc 技能目录里的 SKILL.md（后端扫出来的索引）；商店搜索与安装由后端调官方 skillhub CLI。
import { useCallback, useEffect, useMemo, useState } from 'react'
import { showToast } from '../../lib/toast'
import { skInstall, skList, skRemove, skSearch } from '../../lib/skill'

const EMPTY = []
const SKILLHUB_DOC = 'https://skillhub.cn/install/skillhub.md'

// 技能图标：已装技能用 frontmatter 的 emoji；商店里没装的没有 emoji ⇒ 用名称首字母徽章。
function SkillIcon({ emoji, name }) {
  if (emoji) return <span className="sk-ico sk-ico-emoji">{emoji}</span>
  const ch = String(name || '?').trim().charAt(0).toUpperCase()
  return <span className="sk-ico sk-ico-letter">{ch}</span>
}

// 分类标签：官方商店没有 category 字段 ⇒ 用有真源的「命名空间 / 来源」（商店按命名空间组织）。
function SkillCategory({ ns, source }) {
  const src = source === 'community' ? '社区' : (source || '')
  return (
    <span className="sk-cat">
      {ns ? <span className="sk-cat-ns">{ns}</span> : null}
      {src ? <span className="sk-cat-src">{src}</span> : null}
    </span>
  )
}

// 顶部两个页签卡片：商店 / 已安装。
function TabBar({ tab, onTab }) {
  return (
    <div className="sk-tabs">
      <button type="button" className={tab === 'store' ? 'sk-tab on' : 'sk-tab'} onClick={() => onTab('store')}>
        商店
      </button>
      <button type="button" className={tab === 'installed' ? 'sk-tab on' : 'sk-tab'} onClick={() => onTab('installed')}>
        已安装
      </button>
    </div>
  )
}

// 商店未安装：只给官方文档地址。
function StoreUnavailable() {
  return (
    <div className="z-set-group">
      <div className="z-set-h">商店<span className="z-set-src">skillhub 未安装</span></div>
      <p className="z-set-note">
        安装文档：<code className="sk-mono">{SKILLHUB_DOC}</code>
      </p>
    </div>
  )
}

// 搜索条：关键词 + 搜索按钮。
function SearchBar({ query, busy, onQuery, onSearch }) {
  return (
    <label className="ctx-field">
      <span className="ctx-field-lb">搜索</span>
      <div className="sk-bar">
        <input
          className="sd-input ctx-inp"
          data-testid="sk-search-input"
          value={query}
          disabled={busy}
          onChange={(e) => onQuery(e.target.value)}
        />
        <button type="button" className="z-btn pri" data-testid="sk-search" onClick={onSearch} disabled={busy}>
          搜索
        </button>
      </div>
    </label>
  )
}

// 手动安装条：直接填 slug 安装。
function InstallBar({ slug, busy, onSlug, onInstall }) {
  return (
    <label className="ctx-field">
      <span className="ctx-field-lb">安装</span>
      <div className="sk-bar">
        <input
          className="sd-input ctx-inp sk-mono"
          data-testid="sk-install-input"
          value={slug}
          disabled={busy}
          placeholder="@命名空间/名称"
          onChange={(e) => onSlug(e.target.value)}
        />
        <button
          type="button"
          className="z-btn pri"
          data-testid="sk-install"
          onClick={() => onInstall(slug)}
          disabled={busy}
        >
          安装
        </button>
      </div>
    </label>
  )
}

// 商店技能卡片：图标 + 名称 + 版本 + 分类 + 说明 + 安装；「详情」展开时该卡跨整行。
function StoreCard({ hit, emoji, open, busy, onOpen, onInstall }) {
  return (
    <li
      className={open ? 'sk-card sk-card-on' : 'sk-card'}
      onClick={() => onOpen(hit.slug)}
    >
      <div className="sk-card-top">
        <SkillIcon emoji={emoji} name={hit.name || hit.slug} />
        <span className="sk-card-name">{hit.name || hit.slug}</span>
        {hit.version ? <span className="sk-card-ver">{hit.version}</span> : null}
      </div>
      <SkillCategory ns={hit.ns} source={hit.source} />
      <p className="sk-card-desc">{hit.description}</p>
      <div className="sk-card-act" onClick={(e) => e.stopPropagation()}>
        <button type="button" className="z-btn" data-testid="sk-open-hit" onClick={() => onOpen(hit.slug)}>
          {open ? '收起' : '详情'}
        </button>
        <button
          type="button"
          className="z-btn pri"
          data-testid="sk-install-hit"
          disabled={busy}
          onClick={() => onInstall(hit.slug)}
        >
          安装
        </button>
      </div>
      {open ? (
        <div className="sk-detail">
          <div className="sk-detail-row">
            <span className="sk-detail-k">slug</span>
            <span className="sk-mono">{hit.slug}</span>
          </div>
          <div className="sk-detail-row">
            <span className="sk-detail-k">分类</span>
            <span className="sk-mono">{hit.ns || hit.source || '—'}</span>
          </div>
        </div>
      ) : null}
    </li>
  )
}

// 商店页：搜索 + 结果网格（一行 3 个）+ 手动安装条。
function StoreGroup(props) {
  if (!props.cli.available) return <StoreUnavailable />
  const { hits, out, busy, openSlug, emojiMap } = props
  return (
    <div className="z-set-group">
      <div className="z-set-h">商店<span className="z-set-src">skillhub</span></div>
      <SearchBar query={props.query} busy={busy} onQuery={props.onQuery} onSearch={props.onSearch} />
      {hits.length ? (
        <ul className="sk-grid">
          {hits.map((h) => (
            <StoreCard
              key={h.slug}
              hit={h}
              emoji={emojiMap[h.slug]}
              open={openSlug === h.slug}
              busy={busy}
              onOpen={props.onOpen}
              onInstall={props.onInstall}
            />
          ))}
        </ul>
      ) : null}
      <InstallBar slug={props.slug} busy={busy} onSlug={props.onSlug} onInstall={props.onInstall} />
      {out ? <pre className="ctx-pre" data-testid="sk-out">{out}</pre> : null}
    </div>
  )
}

// 已装技能行：图标 + 名字 + 来源 + 说明 + 卸载。
function InstalledRow({ skill, onRemove }) {
  return (
    <li className="z-set-row">
      <SkillIcon emoji={skill.emoji} name={skill.name} />
      <span className="sk-name">{skill.name}</span>
      <span className="sk-src">{skill.rel || skill.name}</span>
      <span className="sk-desc">{skill.description || '—'}</span>
      <button type="button" className="z-btn" onClick={() => onRemove(skill.rel || skill.name)}>卸载</button>
    </li>
  )
}

// 已安装页：技能列表（空态走「未安装技能」）。
function InstalledGroup({ skills, dir, onRemove }) {
  return (
    <div className="z-set-group">
      <div className="z-set-h">已安装<span className="z-set-src sk-mono">{dir}</span></div>
      {skills.length ? (
        <ul className="z-set-list">
          {skills.map((s) => (
            <InstalledRow key={s.rel || s.name} skill={s} onRemove={onRemove} />
          ))}
        </ul>
      ) : (
        <div className="sk-empty">未安装技能</div>
      )}
    </div>
  )
}

// 已装列表状态：扫描结果 + 卸载。
function useInstalled() {
  const [skills, setSkills] = useState(EMPTY)
  const [cli, setCli] = useState({ available: false })
  const [dir, setDir] = useState('')

  const reload = useCallback(async () => {
    const res = await skList()
    setSkills(res.skills || EMPTY)
    setCli({ available: !!res.cli_available })
    setDir(res.skills_dir || '')
  }, [])

  useEffect(() => {
    reload().catch(() => {})
  }, [reload])

  const onRemove = useCallback(async (name) => {
    try {
      await skRemove(name)
      showToast(`已卸载 ${name}`)
    } catch (e) {
      showToast(e?.message || String(e))
    }
    reload().catch(() => {})
  }, [reload])

  return { skills, cli, dir, onRemove, reload }
}

// 商店动作：搜索（拿结构化结果）/ 安装（按 slug）/ 展开详情。
function useStoreActions(reload) {
  const [query, setQuery] = useState('')
  const [slug, setSlug] = useState('')
  const [hits, setHits] = useState(EMPTY)
  const [out, setOut] = useState('')
  const [openSlug, setOpenSlug] = useState('')
  const [busy, setBusy] = useState(false)
  const [err, setErr] = useState('')

  const onSearch = useCallback(async () => {
    if (!query.trim()) return
    setBusy(true)
    setErr('')
    try {
      const res = await skSearch(query.trim())
      const list = res.results || EMPTY
      setHits(list)
      setOut(list.length ? '' : (res.output || ''))
    } catch (e) {
      setErr(e?.message || String(e))
    }
    setBusy(false)
  }, [query])

  const onInstall = useCallback(async (target) => {
    const want = String(target || '').trim()
    if (!want) return
    setBusy(true)
    setErr('')
    try {
      const res = await skInstall(want)
      setOut(res.output || '')
      const rc = Number(res.exit_code) || 0
      const done = res.installed || rc === 0
      showToast(done ? `已安装 ${want}` : `安装失败（退出码 ${rc}）`)
    } catch (e) {
      setErr(e?.message || String(e))
    }
    setBusy(false)
    reload().catch(() => {})
  }, [reload])

  const onOpen = useCallback((target) => {
    setOpenSlug((cur) => (cur === target ? '' : target))
  }, [])

  return { query, slug, hits, out, openSlug, busy, err, setQuery, setSlug, onSearch, onOpen, onInstall }
}

export default function SkillSettings() {
  const [tab, setTab] = useState('store')
  const inst = useInstalled()
  const store = useStoreActions(inst.reload)
  const emojiMap = useMemo(() => {
    const map = {}
    for (const s of inst.skills) map[s.rel || s.name] = s.emoji || ''
    return map
  }, [inst.skills])
  return (
    <div className="sd-page">
      <div className="sd-page-scroll">
        <TabBar tab={tab} onTab={setTab} />
        {store.err ? <div className="z-set-err" role="alert">{store.err}</div> : null}
        {tab === 'store' ? (
          <StoreGroup
            cli={inst.cli}
            query={store.query}
            slug={store.slug}
            hits={store.hits}
            out={store.out}
            busy={store.busy}
            openSlug={store.openSlug}
            emojiMap={emojiMap}
            onQuery={store.setQuery}
            onSlug={store.setSlug}
            onSearch={store.onSearch}
            onOpen={store.onOpen}
            onInstall={store.onInstall}
          />
        ) : (
          <InstalledGroup skills={inst.skills} dir={inst.dir} onRemove={inst.onRemove} />
        )}
      </div>
    </div>
  )
}
