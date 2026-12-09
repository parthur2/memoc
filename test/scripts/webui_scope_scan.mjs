// test/scripts/webui_scope_scan.mjs —— 前端源码的模块级自由变量扫描（babel 作用域分析）。
//
// 为什么需要它：
//   vite / rollup 对「用了但没 import 的标识符」**不报错**（当成全局变量处理），
//   ⇒ 漏 import 只会在运行时炸（本项目就踩过：拆 App.jsx 时漏了 HomePage 的 import，
//   首屏白屏 ReferenceError，编译期全绿）。
//   本扫描器用 @babel/parser + @babel/traverse 做作用域解析，
//   把「引用了但本模块没绑定」的名字全部列出来 —— 编译期就能看见。
//
// 用法：node webui_scope_scan.mjs [扫描根目录]
// 输出：每行 "<相对路径>: <自由变量名，空格分隔>"；无自由变量的文件也会列出来（name 为空）。
// 退出码：有自由变量 ⇒ 1，否则 0。
import { createRequire } from 'node:module'
import { fileURLToPath } from 'node:url'
import { readFileSync, readdirSync, statSync } from 'node:fs'
import { join, resolve, relative, extname } from 'node:path'

const REPO = resolve(fileURLToPath(new URL('../../', import.meta.url)))
const WEBUI = join(REPO, 'webui')
// @babel/parser / @babel/traverse 由 vite 工具链带入 webui/node_modules —— 从那里显式 require，
// 不依赖本脚本所在的目录能解析到（脚本在 test/scripts/，与 webui/node_modules 不同级）。
const require = createRequire(join(WEBUI, 'package.json'))
const { parse } = require('@babel/parser')
const _traverse = require('@babel/traverse')
const traverse = _traverse.default || _traverse

// 浏览器 / Node 内建全局 —— 这些不是「漏 import」
const GLOBALS = new Set([
  'window', 'document', 'console', 'globalThis', 'undefined', 'NaN', 'Infinity',
  'Math', 'JSON', 'Object', 'Array', 'String', 'Number', 'Boolean', 'Symbol',
  'Promise', 'Error', 'TypeError', 'RangeError', 'SyntaxError', 'ReferenceError',
  'Date', 'RegExp', 'Map', 'Set', 'WeakMap', 'WeakSet', 'Proxy', 'Reflect', 'Intl',
  'BigInt', 'setTimeout', 'clearTimeout', 'setInterval', 'clearInterval',
  'requestAnimationFrame', 'cancelAnimationFrame', 'queueMicrotask',
  'fetch', 'Headers', 'Request', 'Response', 'URL', 'URLSearchParams', 'Blob',
  'File', 'FileReader', 'FormData', 'AbortController', 'TextDecoder', 'TextEncoder',
  'Uint8Array', 'Int8Array', 'Uint8ClampedArray', 'Float32Array', 'Float64Array',
  'ArrayBuffer', 'DataView', 'crypto', 'performance', 'navigator', 'location',
  'history', 'localStorage', 'sessionStorage', 'structuredClone',
  'ResizeObserver', 'IntersectionObserver', 'MutationObserver', 'EventSource',
  'Image', 'AudioContext', 'webkitAudioContext', 'Notification', 'Worker',
  'atob', 'btoa', 'encodeURIComponent', 'decodeURIComponent', 'escape', 'unescape',
  'parseInt', 'parseFloat', 'isNaN', 'isFinite', 'eval', 'arguments',
  'process', 'require', 'module', 'exports', '__dirname', '__filename',
  'alert', 'confirm', 'prompt', 'self', 'top', 'parent', 'frames', 'CSS', 'DOMParser',
  'XMLSerializer',   // DOM 序列化内建（与 DOMParser 同族；SVG 兜底渲染用它把 DOM 转回 SVG 文本）
  // DOM 构造器 / 事件类型 / 其它浏览器内建
  'Event', 'CustomEvent', 'EventTarget', 'MessageEvent', 'MessageChannel', 'MessagePort',
  'Node', 'Element', 'HTMLElement', 'HTMLInputElement', 'HTMLTextAreaElement',
  'DocumentFragment', 'Text', 'Comment', 'ShadowRoot', 'XMLHttpRequest',
  'KeyboardEvent', 'MouseEvent', 'PointerEvent', 'WheelEvent', 'FocusEvent',
  'InputEvent', 'DragEvent', 'TouchEvent', 'ClipboardEvent', 'StorageEvent',
  'TransitionEvent', 'AnimationEvent', 'PopStateEvent', 'HashChangeEvent',
  'PromiseRejectionEvent', 'AbortSignal', 'WebSocket', 'BroadcastChannel',
  'matchMedia', 'getComputedStyle', 'getSelection', 'requestIdleCallback',
  'cancelIdleCallback', 'scrollTo', 'scrollBy', 'open', 'close', 'print',
  'focus', 'blur', 'postMessage', 'screen', 'visualViewport', 'speechSynthesis',
  'ResizeObserver', 'IntersectionObserver', 'MutationObserver', 'PerformanceObserver',
])

const ROOT = resolve(process.argv[2] || join(WEBUI, 'src'))
const SKIP_DIRS = new Set(['node_modules', 'dist', 'tmp', '__pycache__'])

function walk(dir, out) {
  for (const name of readdirSync(dir)) {
    if (SKIP_DIRS.has(name)) continue
    const p = join(dir, name)
    const st = statSync(p)
    if (st.isDirectory()) walk(p, out)
    else if (['.js', '.jsx'].includes(extname(p))) out.push(p)
  }
  return out
}

function freeVars(code) {
  const ast = parse(code, {
    sourceType: 'module',
    plugins: ['jsx', 'classProperties', 'objectRestSpread', 'optionalChaining',
      'nullishCoalescingOperator', 'topLevelAwait', 'dynamicImport'],
  })
  const free = new Set()
  traverse(ast, {
    Identifier(p) {
      if (!p.isReferencedIdentifier()) return
      const n = p.node.name
      if (GLOBALS.has(n)) return
      if (p.scope.hasBinding(n)) return
      free.add(n)
    },
    JSXIdentifier(p) {
      const n = p.node.name
      if (!n) return
      // ⚠ 元素名是**节点字段**（JSXOpeningElement.name）⇒ 用 p.key 判定；
      //   用 listKey 会恒为 false（JSXOpeningElement.name 不是数组）。
      const parent = p.parentPath
      let isRef = false
      if (parent.isJSXOpeningElement() || parent.isJSXClosingElement()) {
        isRef = p.key === 'name'
      } else if (parent.isJSXMemberExpression()) {
        isRef = p.key === 'object'      // <Foo.Bar> 的 Foo 是变量；Bar 是属性名
      }
      if (!isRef) return
      if (/^[a-z]/.test(n) || n.includes('-')) return   // HTML 内建标签
      if (GLOBALS.has(n)) return
      if (p.scope.hasBinding(n, true)) return
      free.add(n)
    },
  })
  return [...free].sort()
}

const files = walk(ROOT, [])
let bad = 0
for (const f of files) {
  let names
  try {
    names = freeVars(readFileSync(f, 'utf8'))
  } catch (e) {
    // 语法错也要报出来（不能整批崩掉，否则看不出是哪个文件坏了）
    names = ['__PARSE_ERROR__:' + String(e.message || e).split('\n')[0]]
  }
  if (names.length) bad++
  console.log(`${relative(REPO, f).replace(/\\/g, '/')}: ${names.join(' ')}`)
}
console.error(`扫描 ${files.length} 个前端文件，${bad} 个存在自由变量`)
process.exit(bad ? 1 : 0)
