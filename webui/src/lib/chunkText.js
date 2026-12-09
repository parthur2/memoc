// chunkText.js —— 增量文本的**分块存储 + 惰性 join**（根治「每条 delta 都把巨串 flatten」）。
// 背景：流式正文/思考是不断增长的巨串；`s += d` 虽是摊还 O(1)，但每次读它都要 flatten（重分配 n 字节）⇒ k 条 delta ⇒ O(k·n) 字节垃圾。
// 口径：普通字符串（DB 装载的历史消息、老数据）与分块（流式中的）共存 ⇒ `textOf()` 两种都吃，调用方不用关心来源。

const MARK = '__chunkText'

// 构造分块文本（text = 初始全文）。
export function makeChunkText(text = '') {
  const s = typeof text === 'string' ? text : ''
  return { [MARK]: true, chunks: s ? [s] : [], len: s.length }
}

// 是不是分块文本。
export function isChunkText(v) {
  return !!v && typeof v === 'object' && v[MARK] === true
}

// 往文本上追加一块（O(1)）；返回**新的**文本值（不动原对象 ⇒ 旧状态不被改写）。
export function pushChunk(value, delta) {
  const d = typeof delta === 'string' ? delta : ''
  const base = isChunkText(value) ? value : makeChunkText(typeof value === 'string' ? value : '')
  if (!d) return base
  return { [MARK]: true, chunks: [...base.chunks, d], len: base.len + d.length }
}

// 取全文（普通字符串原样返回；分块则惰性 join —— 不缓存，避免与分块各存一份）。
export function textOf(value) {
  if (typeof value === 'string') return value
  if (!isChunkText(value)) return ''
  return value.chunks.join('')
}

// 文本长度（分块直接读计数 ⇒ 不必物化整条）。
export function textLen(value) {
  if (typeof value === 'string') return value.length
  if (!isChunkText(value)) return 0
  return value.len
}

// 取前 n 个字符（**只 join 够用的块** ⇒ 前缀读取不必物化整条巨串）。
export function textPrefix(value, n) {
  const limit = Math.max(0, Number(n) || 0)
  if (typeof value === 'string') return value.slice(0, limit)
  if (!isChunkText(value) || limit === 0) return ''
  if (value.len <= limit) return value.chunks.join('')
  const out = []
  let acc = 0
  for (const c of value.chunks) {
    if (acc >= limit) break
    out.push(c)
    acc += c.length
  }
  const s = out.join('')
  return s.length > limit ? s.slice(0, limit) : s
}
