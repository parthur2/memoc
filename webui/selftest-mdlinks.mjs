// selftest-mdlinks.mjs —— markdown 链接分类 / 路径解析 / 菜单项的纯函数自检
// 覆盖：链接种类（网址 / 本地网页 / 本地文件 / 外部协议 / 锚点）、相对路径按文档目录解析、默认打开方式、右键菜单项。
// 纯函数、不碰 DOM/桥 ⇒ 无需 window 桩。

const {
  classifyMdLink, mdDirOf, mdFileUrl, resolveMdFilePath, mdLinkDefaultAction, mdLinkMenuItems,
} = await import('./src/lib/mdLinks.js')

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

console.log('=== 1 链接分类 ===')
check('http 网址', classifyMdLink('http://a.com/x').kind, 'url')
check('https 网址', classifyMdLink('https://a.com').kind, 'url')
check('大写 HTTPS 也算网址', classifyMdLink('HTTPS://a.com').kind, 'url')
check('本地 .html', classifyMdLink('./a/b.html').kind, 'html')
check('本地 .htm', classifyMdLink('b.htm').kind, 'html')
check('本地 .md', classifyMdLink('doc/a.md').kind, 'file')
check('本地 .txt', classifyMdLink('a.txt').kind, 'file')
check('绝对路径 .md', classifyMdLink('D:/proj/a.md').kind, 'file')
check('file:// 的 .html', classifyMdLink('file:///C:/a/b.html').kind, 'html')
check('file:// 的 .md', classifyMdLink('file:///C:/a/b.md').kind, 'file')
check('mailto 是外部协议', classifyMdLink('mailto:x@y.com').kind, 'ext')
check('tel 是外部协议', classifyMdLink('tel:123').kind, 'ext')
check('# 锚点', classifyMdLink('#sec').kind, 'anchor')
check('空链接', classifyMdLink('').kind, 'none')
check('空白链接', classifyMdLink('   ').kind, 'none')
check('查询串不参与类型判定', classifyMdLink('a.md?x=1').kind, 'file')
check('锚点后缀不参与类型判定', classifyMdLink('a.html#top').kind, 'html')
check('网址原样带回', classifyMdLink('https://a.com/x?y=1').url, 'https://a.com/x?y=1')
check('file:// 转成本地路径', classifyMdLink('file:///C:/a/b.md').path, 'C:/a/b.md')
check('file:// 的 UNC', classifyMdLink('file://srv/share/a.md').path, 'srv/share/a.md')

console.log('=== 2 基准目录 ===')
check('取所在目录', mdDirOf('D:/proj/doc/a.md'), 'D:/proj/doc')
check('反斜杠也认', mdDirOf('D:\\proj\\doc\\a.md'), 'D:/proj/doc')
check('根目录文件没有目录', mdDirOf('/a.md'), '')
check('空路径没有目录', mdDirOf(''), '')

console.log('=== 3 相对路径解析 ===')
check('相对路径按基准目录拼', resolveMdFilePath('b.md', 'D:/proj/doc'), 'D:/proj/doc/b.md')
check('上级目录被归一', resolveMdFilePath('../b.md', 'D:/proj/doc'), 'D:/proj/b.md')
check('当前目录前缀被去掉', resolveMdFilePath('./b.md', 'D:/proj'), 'D:/proj/b.md')
check('绝对路径原样', resolveMdFilePath('D:/x/b.md', 'D:/proj'), 'D:/x/b.md')
check('POSIX 绝对路径原样', resolveMdFilePath('/x/b.md', 'D:/proj'), '/x/b.md')
check('没有基准目录 ⇒ 定位不到', resolveMdFilePath('b.md', ''), '')
check('空路径', resolveMdFilePath('', 'D:/proj'), '')

console.log('=== 4 默认打开方式 ===')
check('网址 ⇒ 内置浏览器', mdLinkDefaultAction('url'), 'builtin')
check('本地网页 ⇒ 内置浏览器', mdLinkDefaultAction('html'), 'builtin')
check('本地文件 ⇒ 文件查看', mdLinkDefaultAction('file'), 'fileview')
check('外部协议 ⇒ 系统程序', mdLinkDefaultAction('ext'), 'external')
check('锚点不接管', mdLinkDefaultAction('anchor'), 'none')
check('空链接不接管', mdLinkDefaultAction('none'), 'none')

console.log('=== 5 右键菜单项 ===')
check('网址菜单', mdLinkMenuItems('url').map((i) => i.key), ['builtin', 'external', 'copy'])
check('本地网页菜单', mdLinkMenuItems('html').map((i) => i.key), ['builtin', 'external', 'copy'])
check('本地文件菜单', mdLinkMenuItems('file').map((i) => i.key), ['fileview', 'copy'])
check('外部协议菜单', mdLinkMenuItems('ext').map((i) => i.key), ['external', 'copy'])
check('菜单文案', mdLinkMenuItems('url').map((i) => i.label),
  ['用内置浏览器打开', '用默认浏览器打开', '复制链接地址'])
check('文件菜单文案', mdLinkMenuItems('file').map((i) => i.label),
  ['在文件查看中打开', '复制链接地址'])

console.log('=== 6 本地路径 → file:// URL ===')
check('绝对路径', mdFileUrl('C:/proj/doc/page.html'), 'file:///C:/proj/doc/page.html')
check('反斜杠换成斜杠', mdFileUrl('C:\\proj\\doc\\page.html'), 'file:///C:/proj/doc/page.html')
check('已经是 file:// 就原样', mdFileUrl('file:///C:/a.html'), 'file:///C:/a.html')
check('UNC 路径', mdFileUrl('//srv/share/a.html'), 'file://srv/share/a.html')
check('空路径', mdFileUrl(''), '')

console.log(`\n${passed} PASS / ${failed} FAIL`)
if (failed > 0) process.exit(1)

// 跑法（webui 目录下，两步；与 selftest-web-browser.mjs 同款）：
//   ./node_modules/.bin/esbuild selftest-mdlinks.mjs --bundle --platform=node \
//     --format=esm --outfile=tmp/mdlinks.bundle.mjs && node tmp/mdlinks.bundle.mjs
