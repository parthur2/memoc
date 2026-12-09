// bridge_switchable.mjs —— 给 e2e 测试用的 bridge 替身（**只给本测试驱动 useRunModels 用**）。
//
// 为什么需要它：useRunModels 有两条事件入口 ——
import * as chat from '../src/lib/bridge_chat.js'

export const onChatEvent = chat.onChatEvent

let globalOn = true
//   ① per-sid 订阅（onChatEvent(sid, fn)，每个已知 sid 一份）；
//   ② 进程级兜底（onAnyChatEvent，用于「还没订阅过的 sid」）。
// 进程级通道开关：false ⇒ onAnyChatEvent 变成空订阅（事件只能走 per-sid 订阅）。
export function setGlobalOn(v) { globalOn = !!v }
export function getGlobalOn() { return globalOn }

//   两条都在时，①失效（只订阅 active sid）会被②兜住 ⇒ 测不出「①是不是真的每个 sid 都订阅了」。
//   本替身让②可开关：关掉它 ⇒ 事件**只能**靠①进来 ⇒ ①的覆盖度就能被断言锁死。
export function onAnyChatEvent(fn) {
  if (!globalOn) return () => {}
  return chat.onAnyChatEvent(fn)
}
