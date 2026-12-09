// chunktext.test.mjs —— 分块文本（lib/chunkText.js）的纯函数契约（纯 Node，不需要浏览器）
// 跑法：cd webui && node e2e/chunktext.test.mjs；场景清单与踩坑见 test/index.md
import path from 'path'
import { fileURLToPath, pathToFileURL } from 'url'

const here = path.dirname(fileURLToPath(import.meta.url))
const webuiRoot = path.resolve(here, '..')
// 动态 import 源码里的纯函数（.js 在 node 下会提示「按 ESM 重新解析」—— 静音它，别刷屏）。
process.removeAllListeners('warning')
const { makeChunkText, isChunkText, pushChunk, textOf, textLen, textPrefix } =
  await import(pathToFileURL(path.join(webuiRoot, 'src/lib/chunkText.js')).href)

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else {
    fail++; failures.push(name + (detail ? ' — ' + detail : ''))
    console.log('  FAIL  ' + name + (detail ? ' — ' + detail : ''))
  }
}

console.log('\nT1 基本形态')
const a = makeChunkText('abc')
check('makeChunkText 是分块文本', isChunkText(a))
check('textOf 取回全文', textOf(a) === 'abc', textOf(a))
check('textLen 取回长度', textLen(a) === 3, String(textLen(a)))

console.log('\nT2 追加不改旧值（旧状态不能被回溯改写）')
const b = pushChunk(a, 'de')
check('追加后全文正确', textOf(b) === 'abcde', textOf(b))
check('原对象仍是 abc（旧状态没被改写）', textOf(a) === 'abc', textOf(a))
check('原对象与新对象不是同一个', a !== b)
check('追加是分块（块数 +1，不是拼成一条）', b.chunks.length === 2, String(b.chunks.length))

console.log('\nT3 流式追加 1000 次（模拟一条长消息）')
let cur = makeChunkText('')
let want = ''
for (let i = 0; i < 1000; i += 1) {
  cur = pushChunk(cur, 'x' + i)
  want += 'x' + i
}
check('全文拼接正确', textOf(cur) === want, `${textOf(cur).length} vs ${want.length}`)
check('仍是 1000 块（没有每次重拼成一条）', cur.chunks.length === 1000, String(cur.chunks.length))
check('textLen 与全文长度一致', textLen(cur) === textOf(cur).length)

console.log('\nT4 普通字符串（DB 装载的历史消息）原样通过')
check('textOf(普通字符串) 原样', textOf('hello') === 'hello')
check('textLen(普通字符串) 正确', textLen('hello') === 5)
check('textPrefix(普通字符串) 正确', textPrefix('hello', 3) === 'hel')
check('isChunkText(普通字符串) 为假', isChunkText('hello') === false)

console.log('\nT5 空值与非法值不炸')
check('textOf(null) = 空串', textOf(null) === '')
check('textOf(undefined) = 空串', textOf(undefined) === '')
check('textOf({}) = 空串', textOf({}) === '')
check('textLen(null) = 0', textLen(null) === 0)
check('textPrefix(null, 5) = 空串', textPrefix(null, 5) === '')

console.log('\nT6 前缀读取只取够用的块（不必物化整条巨串）')
const big = pushChunk(makeChunkText('A'.repeat(100)), 'B'.repeat(100))
check('前缀长度正确', textPrefix(big, 50).length === 50)
check('前缀内容正确', textPrefix(big, 50) === 'A'.repeat(50))
check('前缀超出长度 ⇒ 全给', textPrefix(big, 9999).length === 200)
check('前缀为 0 ⇒ 空串', textPrefix(big, 0) === '')
check('前缀不物化整条（只 join 够用的块）', textPrefix(big, 50) !== textOf(big))

console.log('\nT7 pushChunk 的边界')
check('pushChunk(空 delta) 原样返回', pushChunk(a, '') === a)
check('pushChunk(undefined 起点) 可用', textOf(pushChunk(undefined, 'x')) === 'x')
check('pushChunk(普通字符串起点) 可用', textOf(pushChunk('ab', 'c')) === 'abc')

console.log(`\n${'='.repeat(50)}`)
console.log(`PASS ${pass} / ${pass + fail}`)
if (fail) {
  console.log('FAIL 明细：')
  failures.forEach((f2) => console.log('  - ' + f2))
  process.exit(1)
}
console.log('ALL PASS')
