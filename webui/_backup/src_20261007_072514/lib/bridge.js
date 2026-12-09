// cppBridge 封装：与 C++ 主程序通信。
// 由 ProcRH::OnContextCreated 把 cppBridge 注入到每个 frame 的全局对象；
// 结果经 window.onCppResult 回调投递到发起请求的 frame。

let seq = 0
const pendingExec = new Map()

export function bridgeAvailable() {
  return typeof window.cppBridge === 'function'
}

export function callBridge(cmd, a, b, c) {
  if (bridgeAvailable()) {
    window.cppBridge(cmd, a, b, c)
    return true
  }
  return false
}

// 执行脚本，返回 Promise<{ ok, output, exitCode }>
export function bridgeExec(lang, code, timeout = 20000) {
  const reqId = ++seq
  return new Promise((resolve, reject) => {
    if (!callBridge('exec', lang, code, String(reqId))) {
      reject(new Error('cppBridge 不可用（请在 ProcGroupDemo 桌面壳内运行）'))
      return
    }
    pendingExec.set(reqId, { resolve, reject })
    setTimeout(() => {
      if (pendingExec.delete(reqId)) reject(new Error('执行超时'))
    }, timeout)
  })
}

// 由 C++ 回传的结果统一按 reqId 分发
window.onCppResult = function (res) {
  if (res && typeof res === 'object' && res.reqId != null) {
    const p = pendingExec.get(res.reqId)
    if (p) {
      pendingExec.delete(res.reqId)
      p.resolve(res)
    }
  }
}
