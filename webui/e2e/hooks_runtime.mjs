// hooks_runtime.mjs —— 一个够用的 React hooks 运行时（**只给 e2e 测试驱动 hook 用**，不是 React 实现）。
//
// 为什么需要它：webui 没装 jsdom / react-test-renderer ⇒ Node 里跑不了真实 React 的 effect；
let current = null

// 依赖比较：同长度且逐项 Object.is（与 React 的语义一致）。
function depsEqual(a, b) {
  if (!a || !b) return false
  if (a.length !== b.length) return false
  for (let i = 0; i < a.length; i++) if (!Object.is(a[i], b[i])) return false
  return true
}

// 取（或建）本实例的第 i 个槽位。
function slotOf(inst, i, make) {
  if (!inst.slots[i]) inst.slots[i] = make()
  return inst.slots[i]
}

export function useState(initial) {
  const inst = current
  const i = inst.idx++
  const slot = slotOf(inst, i, () => ({ value: typeof initial === 'function' ? initial() : initial }))
  const setState = (v) => {
    const next = typeof v === 'function' ? v(slot.value) : v
    if (Object.is(next, slot.value)) return
    slot.value = next
    schedule(inst)
  }
  return [slot.value, setState]
}

export function useReducer(reducer, initialArg, init) {
  const inst = current
  const i = inst.idx++
  const slot = slotOf(inst, i, () => ({ value: init ? init(initialArg) : initialArg }))
  const dispatch = (action) => {
    const next = reducer(slot.value, action)
    if (Object.is(next, slot.value)) return
    slot.value = next
    schedule(inst)
  }
  return [slot.value, dispatch]
}

export function useRef(initial) {
  const inst = current
  const i = inst.idx++
  return slotOf(inst, i, () => ({ current: initial }))
}

export function useMemo(fn, deps) {
  const inst = current
  const i = inst.idx++
  const slot = slotOf(inst, i, () => ({ deps: undefined, value: undefined, has: false }))
  if (!slot.has || !depsEqual(deps, slot.deps)) {
    slot.value = fn()
    slot.deps = deps
    slot.has = true
  }
  return slot.value
}

export function useCallback(fn, deps) {
  return useMemo(() => fn, deps)
}

// effect：依赖变了才排队（提交时先跑上一次的 cleanup，再跑新的）。
export function useEffect(fn, deps) {
  const inst = current
  const i = inst.idx++
  const slot = slotOf(inst, i, () => ({ deps: undefined, fn: null, cleanup: undefined, has: false }))
  const changed = !slot.has || !depsEqual(deps, slot.deps)
  slot.deps = deps
  slot.fn = fn
  slot.has = true
  if (changed) inst.pending.push(slot)
}

// 🔴 提交 effects 期间（committing）状态更新只标记 dirty —— 与 React 一致：
//   更新要等本趟提交完再渲染，否则「effect 里 dispatch ⇒ 立刻重渲染」会让
//   同一批 effect 跑两遍（第二遍用旧闭包 ⇒ 把刚订阅好的 sid 又退订了）。
function render(inst) {
// 渲染一趟：跑 hook 函数 → 提交本趟排队的 effects。
  inst.idx = 0
  inst.pending = []
  current = inst
  try {
    inst.result = inst.fn(inst.props)
  } finally {
    current = null
  }
  const list = inst.pending
  inst.pending = []
  inst.committing = true
  try {
    for (const slot of list) {
      if (typeof slot.cleanup === 'function') { slot.cleanup(); slot.cleanup = undefined }
      slot.cleanup = slot.fn()
    }
  } finally {
    inst.committing = false
  }
}

// 状态更新 ⇒ 重渲染（渲染过程中再更新 ⇒ 循环里继续跑，最多 100 趟防死循环）。
function schedule(inst) {
  inst.dirty = true
  if (inst.looping || inst.committing) return
  inst.looping = true
  try {
    let guard = 0
    while (inst.dirty) {
      inst.dirty = false
      guard += 1
      if (guard > 100) throw new Error('hooks_runtime: 重渲染次数过多（疑似死循环）')
      render(inst)
    }
  } finally {
    inst.looping = false
  }
}

// 挂一个 hook：fn(props) 里调 hook；返回 { result, rerender(props), unmount() }。
export function __renderHook(fn, props) {
  const inst = {
    slots: [], idx: 0, pending: [], dirty: false, looping: false, committing: false,
    result: null, props, fn,
  }
  schedule(inst)
  return {
    get result() { return inst.result },
    rerender(nextProps) {
      if (nextProps !== undefined) inst.props = nextProps
      schedule(inst)
    },
    unmount() {
      for (const slot of inst.slots) {
        if (slot && typeof slot.cleanup === 'function') { slot.cleanup(); slot.cleanup = undefined }
      }
    },
  }
}

//   而 useRunModels 的关键行为**全在 effect 里**（按 sid 订阅 / ensure 不重置 / 计时器推进）。
//   这里实现最小可用的 hooks 语义：状态更新触发重渲染、effect 在渲染后执行、依赖变化先 cleanup、
//   卸载时跑 cleanup。够驱动 useRunModels 的真实代码路径。
//
// 用法：测试里用 vite 的 resolve.alias 把 'react' 指到本文件，再
//   const { __renderHook } = await server.ssrLoadModule('/e2e/hooks_runtime.mjs')
//   const inst = __renderHook((p) => useRunModels(p.sid), { sid: 'A' })
//   inst.result / inst.rerender({ sid: 'B' }) / inst.unmount()
