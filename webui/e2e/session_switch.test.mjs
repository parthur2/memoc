// session_switch.test.mjs —— 「切会话断链 + 孤儿卡渲染口径」的契约测试（2026-10-24）
//
// 本文件锁四件事：
import { createServer } from 'vite'
import fs from 'fs'
import { fileURLToPath } from 'url'
import path from 'path'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')
const repoRoot = path.resolve(webuiRoot, '..')

let pass = 0
let fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++
    failures.push(name + (detail ? ' — ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? ' — ' + detail : ''))
  }
}

// ---- 假桥：把 C++ 侧的三种回包（busy / 正常 / 状态轮询）脚本化 ----
// ⚠ window 只建一次：bridge_core 在**模块加载时**把 onCppResult 挂到 window 上，
//   换 window 对象会让回调丢失 ⇒ 三种场景共用一个 window，只切 mode。
function makeWindow() {
  const w = {
    mode: 'normal',
    sent: [],
    statusCalls: 0,
    cppBridge(cmd, a, b, c, sid) {
      w.sent.push({ cmd, c, sid })
      // create_session：会话登记（chat_start 的前置）。假桥必须回它，否则登记会等满 5s 超时。
      if (cmd === 'create_session') {
        setTimeout(() => {
          w.onCppResult({ ok: true, reqId: Number(c), sessionId: sid })
        }, 0)
        return
      }
      if (cmd === 'chat_start') {
        setTimeout(() => {
          w.onCppResult({
            ok: true, reqId: Number(c), sessionId: sid,
            ...(w.mode === 'busy' ? { busy: true, msg: 'session is busy' } : {}),
          })
        }, 0)
        return
      }
      if (cmd === 'chat_status') {
        w.statusCalls += 1
        const status = w.mode === 'chain-broken'
          ? (w.statusCalls <= 1 ? 'running' : 'idle')
          : 'running'
        setTimeout(() => {
          w.onCppResult({ ok: true, reqId: Number(c), sessionId: sid, status })
        }, 0)
      }
    },
    onCppResult: null,
    onCppEvent: null,
  }
  return w
}

async function rejects(p, re, label) {
  try {
    await p
    check(label, false, '没有 reject（仍挂着）')
    return ''
  } catch (e) {
    const msg = String(e && e.message)
    check(label, re.test(msg), '实际消息：' + msg)
    return msg
  }
}


// 起 vite dev server（随机端口）
async function startServer() {
  const server = await createServer({
    root: webuiRoot,
    configFile: path.join(webuiRoot, 'vite.config.js'),
    server: { host: '127.0.0.1', port: 0, strictPort: false, probePort: false },
  })
  await server.listen()
  const addr = server.httpServer.address()
  const port = typeof addr === 'object' && addr ? addr.port : server.config.server.port
  console.log(`vite dev @ http://127.0.0.1:${port}`)
  return { server }
}

    //   ① 后端「忙」时 chat_start 必须**立即失败**（旧实现 ok:true ⇒ 空等 600s）；
    // ---- ① busy：必须立即失败，不能等 600s ----
async function testBusyFailsFast(ctx) {
  const { fakeWin, bridgeChatStart } = ctx
    fakeWin.mode = 'busy'
    const t0 = Date.now()
    const busyMsg = await rejects(
      bridgeChatStart('hello', 'sid-busy', { doneTimeout: 600000 }),
      /正在运行中|busy/,
      'bridgeChatStart/busy 立即失败（不等 doneTimeout）',
    )
    check('bridgeChatStart/busy 失败耗时 < 3s', Date.now() - t0 < 3000, busyMsg)
}

    //   ② 后端说「跑完了」但没收到 finish ⇒ 必须在秒级报「事件通道中断」（不再等 600s）；
    // ---- ② 断链：后端说跑完了但没 finish ⇒ 秒级报「事件通道中断」 ----
async function testChainBrokenDetected(ctx) {
  const { fakeWin, bridgeChatStart } = ctx
    fakeWin.mode = 'chain-broken'
    fakeWin.statusCalls = 0
    const t1 = Date.now()
    await rejects(
      bridgeChatStart('hello', 'sid-broken', { doneTimeout: 600000 }),
      /事件通道中断/,
      'bridgeChatStart/断链检测报「事件通道中断」',
    )
    const dt = Date.now() - t1
    check('bridgeChatStart/断链检测耗时 < 15s（不再等 600s）', dt < 15000, '实际 ' + dt + 'ms')
}

    //   ③ 正常收到 finish ⇒ 照常 resolve（别把兜底轮询写坏）；
    // ---- ③ 正常路径：收到 finish 事件就 resolve（兜底轮询不能把正常对话写坏） ----
async function testNormalPathResolves(ctx) {
  const { fakeWin, bridgeChatStart } = ctx
    fakeWin.mode = 'normal'
    const okP = bridgeChatStart('hello', 'sid-ok', { doneTimeout: 600000 })
    setTimeout(() => {
      globalThis.window.onCppEvent({ t: 'finish', sid: 'sid-ok', ok: true, summary: 'done' })
    }, 300)
    try {
      const res = await okP
      check('bridgeChatStart/收到 finish 事件即 resolve', !!res && res.t === 'finish')
    } catch (e) {
      check('bridgeChatStart/收到 finish 事件即 resolve', false, String(e && e.message))
    }
}

    //   ④ 源码层防复活：per-sid 发射器接口 + **「更早轮次」块已彻底删除**（2026-10-25 用户要求）。
    // ---- ④ 源码层防复活 ----
async function testSourceGuards(ctx) {
    const emitH = fs.readFileSync(path.join(repoRoot, 'src/midware/_util/uipc_emit.h'), 'utf8')
    const emitCpp = fs.readFileSync(path.join(repoRoot, 'src/midware/_util/uipc_emit.cpp'), 'utf8')
    const runCpp = fs.readFileSync(path.join(repoRoot, 'src/midware/chat/chat_assemble_run.cpp'), 'utf8')
    check('C++/uipc_emit 暴露 per-sid 接口',
      /SetFrameEmitterFor/.test(emitH) && /ClearFrameEmitterFor/.test(emitH))
    check('C++/emitJson 按 sid 查表（per-sid 优先）',
      /g_emitters\.find\(sid\)/.test(emitCpp))
    check('C++/run 绑定用 per-sid 接口',
      /SetFrameEmitterFor\(sid/.test(runCpp))
    // 🔴 解绑现在走 RAII 守卫（ScopedFrameEmitter::reset → ClearFrameEmitterFor(自己的 sid)）：
    //    断言按真源判（run 路径用守卫 + 守卫只清 per-sid 槽 + run 路径不碰全局槽），
    //    别改回找裸 ClearFrameEmitterFor(sid) —— 实现搬家会让它假红。
    check('C++/run 收尾只清自己的 sid（不再清全局槽）',
      /ScopedFrameEmitter/.test(runCpp) &&
      /emitter\.reset\(\)/.test(runCpp) &&
      !/SetFrameEmitter\(nullptr\)/.test(runCpp) &&
      /ClearFrameEmitterFor\(sid_\)/.test(emitH))

    const conv = fs.readFileSync(path.join(webuiRoot, 'src/components/zone/col/Conv.jsx'), 'utf8')
    check('Conv/不再渲染「更早轮次」孤儿块（块名 rblk-extra 已删）', !/rblk-extra/.test(conv))
    check('Conv/不再有孤儿卡渲染开关 showOrphanCards', !/showOrphanCards/.test(conv))
    check('Conv/孤儿工具卡只走「就地补轮块」（older 不进对话区）',
      /older: olderCards, missing: missingCards/.test(conv) && !/orphans\.map/.test(conv))
    check('Conv/顶部有未加载历史的工具调用提示', /orphanNotice/.test(conv))
}

async function main() {
  const { server } = await startServer()
  try {
    const fakeWin = makeWindow()
    globalThis.window = fakeWin
    const { bridgeChatStart } = await server.ssrLoadModule('/src/lib/bridge_chat.js')
    const ctx = { fakeWin, bridgeChatStart }

    await testBusyFailsFast(ctx)
    await testChainBrokenDetected(ctx)
    await testNormalPathResolves(ctx)
    await testSourceGuards(ctx)
  } finally {
    await server.close()
    delete globalThis.window
  }

  console.log(`\n${pass} passed, ${fail} failed`)
  if (fail) {
    for (const f of failures) console.log('  FAILED: ' + f)
    process.exit(1)
  }
}

main().catch((e) => {
  console.error(e)
  process.exit(1)
})

// 起因（用户报障）：
//   ① 切换会话后无法恢复流式显示，报「chat_start 超时：600s 内未收到 finish 事件」；
//   ② 对话末尾「更早轮次 共 N 条」里的工具卡跟实际 roundlist 完全对不上。
//
// 用法（在 webui/ 下）：node e2e/session_switch.test.mjs
// 不依赖 CEF / 不起 memoc.exe；vite 用 JS API 起在随机端口。
