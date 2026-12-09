// PBTree.jsx —— 项目浏览 · 右侧文件树列（固定 220px）
// 内容自上而下：pb-head（项目根路径 + 「N 个展开」）/ 搜索框 / 文件树 / 说明；观感 = VSCode（目录 chevron、文件彩色徽标、子层级只缩进不画竖导线）。
// 🔴 搜索口径（v1.33.0）：**搜整个项目**（走后端 search_project_files，递归遍历项目根，跳过 node_modules/.git 等大目录），不是「已展开范围」（用户 2026-10-21 报障）。

import { useEffect, useMemo, useState } from 'react'
import { Icon } from '../shared/icons'
import { fileBadge, isDirEntry } from '../../../lib/pbFiles'
import { searchProjectFiles } from '../../../lib/projects'

// 搜索结果的空态 / 加载态 / 错态。
function SearchState({ search }) {
  if (search.loading) return <div className="pb-empty">搜索中…</div>
  if (search.err) {
    return (
      <div className="pb-gap">
        搜索失败：{search.err}
      </div>
    )
  }
  if (search.results.length === 0) {
    return <div className="pb-empty">整个项目里没有匹配的文件</div>
  }
  return null
}

// 一行：目录 = chevron + 名称；文件 = 彩色徽标 + 名称。
function TreeRow({ state, path, name, dir, size, isSel, onToggleDir, onToggleFile }) {
  const full = path ? path + '/' + name : name
  const isOpen = !!state.expanded[full]
  const isLoad = !!state.loading[full]
  const isFail = !!state.failed[full]
  const cls = ['trow']
  if (isSel) cls.push('on')
  const badge = dir ? null : fileBadge(name)
  return (
    <div
      key={full}
      className={cls.join(' ')}
      data-path={full}
      data-name={name}
      data-dir={dir ? '1' : '0'}
      onClick={() => (dir ? onToggleDir(full) : onToggleFile(full, name))}
      title={isFail ? `加载失败：${state.failed[full].msg}` : (full + (size ? ` · ${formatSize(size)}` : ''))}
    >
      <span className={`tw${isOpen ? ' open' : ''}${dir ? '' : ' leaf'}`}>
        {dir ? (isLoad ? '·' : <Icon name="chev" size={12} />)
          : (badge ? <span className={`tbadge c-${badge.kind}`}>{badge.letter}</span> : null)}
      </span>
      <span className="tn">{name}</span>
    </div>
  )
}

// 递归渲染一层（深度上限 6，防死循环）。
function renderLevel(state, path, depth, onToggleDir, onToggleFile) {
  const kids = state.cache[path] || []
  const h = []
  for (const k of kids) {
    const full = path ? path + '/' + k.n : k.n
    const isDir = isDirEntry(k)
    h.push(
      <TreeRow
        key={full}
        state={state}
        path={path}
        name={k.n}
        dir={isDir}
        size={k.s}
        isSel={state.openFile === full}
        onToggleDir={onToggleDir}
        onToggleFile={onToggleFile}
      />
    )
    if (isDir && state.expanded[full] && depth < 6) {
      const sub = renderLevel(state, full, depth + 1, onToggleDir, onToggleFile)
      if (sub.length) h.push(<div key={full + '#c'} className="tchild">{sub}</div>)
    }
  }
  return h
}

// 全项目搜索：输入词 + 后端结果（防抖 300ms；切项目 / 改查询词都会重置）。
function useProjectSearch(projectId) {
  const [filter, setFilter] = useState('')
  const [search, setSearch] = useState({ q: '', loading: false, err: '', results: [] })
  const q = filter.trim()

  useEffect(() => {
    if (!q) {
      setSearch({ q: '', loading: false, err: '', results: [] })
      return undefined
    }
    let cancelled = false
    const timer = setTimeout(async () => {
      setSearch((s) => ({ ...s, q, loading: true, err: '' }))
      try {
        const res = await searchProjectFiles({ projectId, query: q })
        if (cancelled) return
        setSearch({ q, loading: false, err: '', results: Array.isArray(res?.matches) ? res.matches : [] })
      } catch (e) {
        if (cancelled) return
        setSearch({ q, loading: false, err: e?.message || String(e), results: [] })
      }
    }, 300)
    return () => { cancelled = true; clearTimeout(timer) }
  }, [q, projectId])

  return { q, filter, setFilter, search }
}

// 搜索命中的文件行（相对项目根的路径显示在名称后面）。
function SearchRow({ hit, projectPath, isSel, onOpenPath }) {
  const badge = fileBadge(hit.n)
  const abs = projectPath ? projectPath + '/' + hit.p : hit.p
  return (
    <div
      className={`trow${isSel ? ' on' : ''}`}
      data-path={abs}
      data-name={hit.n}
      data-search-hit="1"
      onClick={() => onOpenPath(abs, hit.n)}
      title={hit.p + (hit.s ? ` · ${formatSize(hit.s)}` : '')}
    >
      <span className="tw leaf">
        <span className={`tbadge c-${badge.kind}`}>{badge.letter}</span>
      </span>
      <span className="tn">{hit.n}</span>
      <span className="tpath">{hit.p}</span>
    </div>
  )
}

// 搜索结果面板：命中数 + 命中行（搜索态下树被隐藏，不两套结果混一起）。
function SearchPanel({ search, projectPath, openFile, onOpenPath }) {
  return (
    <>
      <div className="pb-hits">
        {search.loading ? '搜索中…' : `匹配 ${search.results.length} 项（全项目）`}
      </div>
      <SearchState search={search} />
      {search.results.length ? (
        <div className="tree">
          {search.results.map((hit) => (
            <SearchRow
              key={hit.p}
              hit={hit}
              projectPath={projectPath}
              isSel={openFile === (projectPath ? projectPath + '/' + hit.p : hit.p)}
              onOpenPath={onOpenPath}
            />
          ))}
        </div>
      ) : null}
    </>
  )
}

export default function PBTree({
  state, projectId, projectPath, onToggleDir, onToggleFile, onOpenPath,
}) {
  const { q, filter, setFilter, search } = useProjectSearch(projectId)

  // 树里「已加载」的行（搜索态下不显示树，避免两套结果混在一起）。
  const tree = useMemo(() => renderLevel(state, projectPath, 0, onToggleDir, onToggleFile),
    [state.cache, state.expanded, state.loading, state.failed, state.openFile, projectPath])

  return (
    <>
      <div className="pb-head">
        <span className="pb-path" title={projectPath}>{projectPath}</span>
        <span className="pb-count">{Object.keys(state.expanded).filter((k) => state.expanded[k]).length} 个展开</span>
      </div>
      <div className="pb-filter">
        <Icon name="search" size={13} />
        <input
          type="text"
          placeholder="搜索整个项目"
          title="按文件名搜索**整个项目**（跳过 node_modules/.git 等大目录）"
          value={filter}
          onChange={(e) => setFilter(e.target.value)}
        />
      </div>
      {q ? (
        <SearchPanel
          search={search}
          projectPath={projectPath}
          openFile={state.openFile}
          onOpenPath={onOpenPath}
        />
      ) : (
        <div className="tree">{tree}</div>
      )}
      <div className="pb-note">
        目录<b>按需展开</b>：点开一个才列它的子项，不预取整棵树。
        搜索框<b>搜整个项目</b>（跳过 node_modules / .git 等大目录）。
      </div>
    </>
  )
}

function formatSize(b) {
  if (b >= 1048576) return (b / 1048576).toFixed(2) + 'M'
  if (b >= 1024) return (b / 1024).toFixed(1) + 'k'
  return b + 'B'
}
