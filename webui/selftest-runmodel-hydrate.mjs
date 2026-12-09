// selftest-runmodel-hydrate.mjs —— 「历史回灌」自检（Z4 TraceBar 的 trace 重建 + 回灌口径不被改回旧版）。
// 跑法（webui 目录）：esbuild selftest-runmodel-hydrate.mjs --bundle --platform=node --format=esm --packages=external --outfile=tmp/hydrate_selftest.bundle.mjs && node tmp/hydrate_selftest.bundle.mjs
// 🔴 背景（用户 2026-11-02 报障）：F5 后 TraceBar 与对话区打架 —— trace[] 从不被 hydrate 恢复 ⇒ 刷新后 trace 空着而 round 已是落库轮号 ⇒「r86 本轮还没有工具调用」，可对话区里同一轮的工具卡明明在。

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const mod = await import('./src/lib/runmodel_hydrate.js')
const applyHydrateFeed = (s, rows) => mod.applyHydrateFeed(s, rows)

let passed = 0
let failed = 0

function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) {
    passed++
    console.log(`PASS  ${name}`)
  } else {
    failed++
    console.log(`FAIL  ${name}  => 实际 ${a} / 期望 ${e}`)
  }
}

// 运行模型的最小骨架（只保留被回灌函数读到的字段）。
function state(over) {
  return {
    sid: 's1', feed: [], trace: [], alerts: [], logs: [], dbLogs: [], dbTree: null,
    subAgents: {}, tasksteps: '', round: 0, startedAtMs: 0, active: false,
    stepDiffs: {}, logDir: '', _hydrate: null,
    ...(over || {}),
  }
}

// 一条库内工具行（形状 = lib/toolLogRows.js 的 toFeedRow）。
function feedRow(over) {
  return {
    key: 'h1', tag: '', group: 'file', name: 'file_read', icon: 'ok', ok: true, running: false,
    round: 86, step: 0, delta: '', plus: '', minus: '', summary: 'a.txt', target: 'a.txt',
    ms: '12ms', out: '', err: '', params: [], note: '', toolcall_id: 0, is_scheduler: false,
    ...(over || {}),
  }
}

// ============ ① trace 必须跟着 feed 一起回灌 ============
const rows = { feed: [feedRow({}), feedRow({ key: 'h2', name: 'shell', round: 87, ms: '30ms' })] }
const after = applyHydrateFeed(state(), rows)
check('回灌后 feed 有两条', after.feed.length, 2)
check('回灌后 trace 跟着 feed 一起重建（不再空着）', after.trace.length, 2)
check('trace 的键与 feed 行一一对应', after.trace.map((t) => t.key), ['h1', 'h2'])
check('trace 带工具名', after.trace.map((t) => t.name), ['file_read', 'shell'])
check('trace 带轮号', after.trace.map((t) => t.round), [86, 87])
check('trace 带耗时', after.trace.map((t) => t.ms), ['12ms', '30ms'])
check('成功的步骤没有失败原因', after.trace.map((t) => t.out), ['', ''])

// ============ ② 失败步骤的失败原因 ============
const failedRows = applyHydrateFeed(state(), {
  feed: [feedRow({ key: 'h3', ok: false, icon: 'err', err: '文件不存在', out: 'noise' })],
})
check('失败步骤带失败原因（取 errormsg，不是 output）', failedRows.trace.map((t) => t.out), ['文件不存在'])

// ============ ③ 实时行不能被回灌冲掉 ============
const mixed = applyHydrateFeed(
  state({ feed: [feedRow({ key: 'live1', name: 'file_write' })], trace: [] }),
  { feed: [feedRow({ key: 'h1', name: 'file_read' })] },
)
check('回灌后历史行与实时行都在', mixed.feed.length, 2)
check('回灌后 trace 也覆盖历史 + 实时', mixed.trace.map((t) => t.name), ['file_read', 'file_write'])

// ============ ④ 空回灌不把已有 trace 清空成空壳以外的形状 ============
const empty = applyHydrateFeed(state({ trace: [{ key: 'x', name: 'n', ok: true, ms: 0, round: 1, out: '' }] }), {})
check('空回灌时 trace 原样保留', empty.trace.length, 1)

// ============ ⑤ 源码层：trace 的重建在回灌函数里（防复活）============
function webuiRoot() {
  const here = path.dirname(fileURLToPath(import.meta.url))
  for (const c of [path.resolve(here, '..'), process.cwd(), path.resolve(here, '..', '..')]) {
    if (fs.existsSync(path.join(c, 'src', 'components', 'zone', 'col', 'ComposerBar.jsx'))) return c
  }
  return path.resolve(here, '..')
}
const root = webuiRoot()
const src = fs.readFileSync(path.join(root, 'src', 'lib', 'runmodel_hydrate.js'), 'utf8')
check('回灌源码里有 trace 重建（traceFromFeed 接在 feed 上）', /traceFromFeed\(feed\)/.test(src), true)
check('回灌源码里有「feed 为空就不动 trace」的守卫', /feed\.length\s*\?/.test(src), true)

console.log(`\n=== selftest-runmodel-hydrate: ${passed} PASS / ${failed} FAIL ===`)
process.exit(failed ? 1 : 0)
