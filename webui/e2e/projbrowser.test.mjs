// projbrowser.test.mjs —— 「项目浏览」左右分区 + 三类预览的静态契约测试（**runner + 核心契约**）。
//
// 需求（用户 2026-10-21，两轮澄清后的最终形态）：
import fs from 'fs'
import path from 'path'
import { libApi, loadSources, read, stripComments, webuiRoot } from './pb_sources.mjs'
import { run as runV133 } from './projbrowser_v133.test.mjs'
import { run as runV134 } from './projbrowser_v134.test.mjs'

let pass = 0, fail = 0
const failures = []
function check(name, cond, detail = '') {
  if (cond) { pass++; console.log('  PASS  ' + name) }
  else { fail++; failures.push(name + (detail ? ' — ' + detail : '')); console.log('  FAIL  ' + name + (detail ? ' — ' + detail : '')) }
}

const {
  comp, compCode, hook, hookCode, tree, treeCode, prev, prevCode, lib, libCode,
  hl, vfont, svgLib, mfix, zpan, imgTools, imgViewer, mermaidBlk, mdJsx, genSet,
  pbScss, mdScss, codehlScss, railScss, tokens, auxPane, auxWidth, auxBar, auxScss,
  useAppState, bridgeFs, bridgeCpp, uiCfg,
} = loadSources()

// ---- 模块：三层树结构（父 = 状态与数据，子 = 树列 / 预览列，判定 = 纯函数 lib）----
check('模块/父组件 ProjectBrowser.jsx 存在', comp.length > 0)
check('模块/子组件 PBTree.jsx（右侧文件树列）存在', tree.length > 0)
check('模块/子组件 PBPreview.jsx（左侧预览列）存在', prev.length > 0)
check('模块/纯函数 lib/pbFiles.js（类型判定 + 路径工具）存在', lib.length > 0)
check('模块/父组件组合两列（pb-main + pb-tree）',
  // 🔴 v1.34.4 起 .pb-tree 的 className 是**模板串**（窄档抽屉要挂 pb-drawer-open）⇒
  //    不能锁死字面量 `className="pb-tree"`，但「两列都在」这件事必须继续锁住。
  /className="pb-main"/.test(comp) && /className=\{[^}]*pb-tree/.test(comp))
check('模块/父组件不自己画树（交给 PBTree）', /import PBTree from '\.\/PBTree'/.test(comp) && /<PBTree/.test(comp))
check('模块/父组件不自己画预览（交给 PBPreview）', /import PBPreview from '\.\/PBPreview'/.test(comp) && /<PBPreview/.test(comp))
check('模块/状态与数据在 hook 里（useProjectBrowser.js）',
  fs.existsSync(path.join(webuiRoot, 'src/components/zone/aside/useProjectBrowser.js'))
  && /useProjectBrowser/.test(comp) && /import \{ useProjectBrowser \}/.test(comp))
check('模块/父组件不再自带 reducer（状态机在 hook 里）',
  !/function reducer/.test(compCode) && !/Reducer/.test(compCode)
  && /function dirReducer/.test(hookCode) && /function fileReducer/.test(hookCode))
check('模块/hook 负责两条后端命令（list_dir / read_text_file）',
  /listDir\(/.test(hook) && /readTextFile\(/.test(hook))
check('模块/组件函数不超长（父组件 ≤ 120 行，按「装配层」定位）',
  comp.split('\n').length <= 120, 'lines=%d' % comp.split('\n').length)

//   ① **项目浏览面板内部分左右区**：右侧区 220px（文件树），剩余区域给左侧；
//   ② 左侧内容用 **pb-vh + pb-view** 两个区块填充；
// ---- 布局：左右分区（树在右 220px，预览在左占剩余）----
check('布局/.pb 是横向 flex（左右分区）',
  /\.pb \{[^}]*display:\s*flex[^}]*flex-direction:\s*row/s.test(pbScss))
check('布局/右侧树列固定 220px',
  /\.pb-tree \{[^}]*flex:0 0 220px[^}]*width:220px/s.test(pbScss))
check('布局/右侧树列有左边分隔线', /\.pb-tree \{[^}]*border-left:1px solid var\(--line-soft\)/s.test(pbScss))
check('布局/左侧预览列吃剩余宽度（flex:1 + min-width:0）',
  /\.pb-main \{[^}]*flex:1[^}]*min-width:0/s.test(pbScss))
check('布局/左侧预览列是竖向 flex（vh 在上、view 在下）',
  /\.pb-main \{[^}]*flex-direction:\s*column/s.test(pbScss))
check('布局/.pb-vh 在预览列里（撑满不裁顶）', /\.pb-vh \{[^}]*flex-shrink:0/s.test(pbScss))
check('布局/.pb-view 撑满剩余高度并自己滚',
  /\.pb-view \{[^}]*flex:1[^}]*min-height:0[^}]*overflow:auto/s.test(pbScss))
check('布局/树列里是 flex column（头/搜索固定、树区自滚）',
  /\.pb-tree \{[^}]*display:flex[^}]*flex-direction:\s*column/s.test(pbScss))
check('布局/树列表自己滚（flex:1 + min-height:0）',
  /\.tree \{[^}]*flex:1[^}]*min-height:0[^}]*overflow-y:auto/s.test(pbScss))

// ---- 结构：pb-head 保留（在右侧树列顶部）+ 搜索框 + 说明 ----
check('结构/pb-head 保留（路径 + 展开计数，在树列里）',
  /className="pb-head"/.test(tree) && /className="pb-path"/.test(tree) && /className="pb-count"/.test(tree))
check('结构/搜索框在树列（放大镜 + placeholder「搜索整个项目」）',
  /className="pb-filter"/.test(tree) && /placeholder="搜索整个项目"/.test(tree) && /name="search"/.test(tree))
check('结构/说明文案在树列底部', /className="pb-note"/.test(tree))
check('结构/树列里没有预览块（预览只在左列）',
  !/pb-vh|pb-view/.test(treeCode))

//   ③ 打开的是代码内容，或者浏览**图片**、**markdown 文档**等文件。
// ---- 预览三类分发 ----
check('预览/代码：pb-view.pb-code 带行号',
  /pb-code/.test(prev) && /className="ln"/.test(prev) && /padStart\(4/.test(prev))
check('预览/markdown：复用 zone/shared/Markdown.jsx',
  /import Markdown from '\.\.\/shared\/Markdown'/.test(prev) && /<Markdown text=/.test(prev))
check('预览/markdown 容器是 pb-view.pb-md', /pb-view pb-md/.test(prev))
check('预览/图片：<img> + file:/// URL（非 SVG 不进后端读内容）',
  /pb-img/.test(prev) && /fileUrl\(absOf\(/.test(prev)
  && /src=\{src\}/.test(prev)
  && /if \(kind === 'image'\) \{\s*if \(isSvgName\(name\)\) await loadSvgSource\(path\)/.test(hook),
  'hook: ' + hook.slice(hook.indexOf("if (kind === 'image')"), hook.indexOf("if (kind === 'image')") + 120))
check('预览/图片容器是 pb-view.pb-imgbox', /pb-view pb-imgbox/.test(prev))
check('预览/图片加载失败如实报错（不显示空白框）',
  /onError/.test(prev) && /imgError/.test(prev) && /img\/error/.test(hook))
check('预览/三种类型都有对应样式',
  /\.pb-view\.pb-code/.test(pbScss) && /\.pb-view\.pb-md/.test(pbScss) && /\.pb-view\.pb-imgbox/.test(pbScss))
check('预览/图片自适应不溢出', /\.pb-img \{[^}]*max-width:100%[^}]*max-height:100%/s.test(pbScss))
check('预览/空态也走 pb-vh + pb-view 两块（不塌成一块）',
  /pb-view pb-plain/.test(prev) && /pb-empty/.test(prev))
check('预览/不支持预览的文件如实提示（不假装读了）',
  /looksBinary/.test(prev) && /不支持预览/.test(prev))

// ---- 类型判定（lib/pbFiles.js）：扩展名口径 + 目录真值判 ----
check('判定/图片扩展名白名单（png/jpg/gif/webp/svg…）',
  /IMAGE_EXTS = new Set/.test(lib) && /'\.png'/.test(lib) && /'\.svg'/.test(lib))
check('判定/markdown 扩展名单独一类', /MD_EXTS = new Set/.test(lib) && /'\.md'/.test(lib))
check('判定/目录按真值判（d 是布尔，不能 d === 1）',
  /entry\.d === true \|\| entry\.d === 1 \|\| entry\.d === '1'/.test(lib))
check('判定/树渲染用 isDirEntry（不再散落 d === 1）',
  /isDirEntry\(k\)/.test(tree) && !/k\.d === 1\b(?! \|\|)/.test(treeCode))
check('判定/行为：previewKind 三类分对（image/markdown/text）',
  libApi.previewKind('a.png') === 'image' && libApi.previewKind('a.md') === 'markdown'
  && libApi.previewKind('a.cpp') === 'text' && libApi.previewKind('a.exe') === 'text'
  && libApi.previewKind('README') === 'text',
  JSON.stringify(['a.png', 'a.md', 'a.cpp', 'a.exe', 'README'].map((n) => libApi.previewKind(n))))
check('判定/行为：目录真值判（true/1/"1" 都是目录，false/0 不是）',
  libApi.isDirEntry({ d: true }) === true && libApi.isDirEntry({ d: 1 }) === true
  && libApi.isDirEntry({ d: '1' }) === true && libApi.isDirEntry({ d: false }) === false
  && libApi.isDirEntry({ d: 0 }) === false)
check('判定/行为：absOf 认盘符绝对路径 / 相对项目根拼接',
  libApi.absOf('D:/x/y.txt', 'D:/root') === 'D:/x/y.txt'
  && libApi.absOf('sub/a.txt', 'D:/root') === 'D:/root/sub/a.txt'
  && libApi.absOf('sub/a.txt', 'D:/root/') === 'D:/root/sub/a.txt')
check('判定/行为：fileUrl 生成 file:/// 绝对 URL（空格转 %23/# 转义）',
  libApi.fileUrl('D:/a b/c.png') === 'file:///D:/a%20b/c.png'
  && libApi.fileUrl('D:/a#b.png') === 'file:///D:/a%23b.png'
  && libApi.fileUrl('D:/x/y.png').startsWith('file:///D:/'),
  libApi.fileUrl('D:/a b/c.png'))
check('判定/行为：fileBadge 给彩色徽标（字母 + 配色分类）',
  libApi.fileBadge('main.cpp').letter === 'c' && libApi.fileBadge('main.cpp').kind === 'code'
  && libApi.fileBadge('a.json').kind === 'cfg' && libApi.fileBadge('a.md').kind === 'doc'
  && libApi.fileBadge('noext').kind === 'other')

// ---- 徽标：彩色类型（VSCode 观感）----
check('徽标/文件行用彩色徽标 tbadge', /className=\{`tbadge c-\$\{badge\.kind\}`\}/.test(tree))
check('徽标/类型分类表存在（code/cfg/web/script/doc）',
  ['code', 'cfg', 'web', 'script', 'doc'].every((k) => lib.includes(`${k}: [`)))
check('徽标/徽标色走 CSS 变量（c-code 等类名）', /\.tbadge\.c-code/.test(pbScss))
check('徽标/目录行用 chevron', /name="chev"/.test(tree))
check('徽标/树行 data-name 可被 E2E 定位', /data-name=\{name\}/.test(tree))

// ---- 样式：VSCode 观感 ----
const trowBlock = (pbScss.match(/\.trow \{[\s\S]*?\n\}/) || [''])[0]
const badgeBlock = (pbScss.match(/\.tbadge \{[\s\S]*?\n\}/) || [''])[0]
const childBlock = (pbScss.match(/\.tchild \{[\s\S]*?\n\}/) || [''])[0]
check('样式/树行是 flex 布局（不再是 4 列 grid）',
  /display:\s*flex/.test(trowBlock) && !/grid-template-columns/.test(trowBlock))
check('样式/徽标是小方块（宽高相等 + 圆角）',
  /width:\s*13px/.test(badgeBlock) && /height:\s*13px/.test(badgeBlock) && /border-radius/.test(badgeBlock))
check('样式/徽标背景走 --file-c-* 变量（不硬编码色值）',
  /background:\s*var\(--file-c-other\)/.test(badgeBlock)
  && !/#[0-9a-fA-F]{3,6}/.test(badgeBlock))
check('样式/子层级只缩进，不画竖导线（无 border-left）', !/border-left/.test(childBlock))
check('样式/当前文件整行高亮（中性底色，不是强调色）',
  /\.trow\.on \{[^}]*background:\s*var\(--hover-2\)/.test(pbScss))
check('样式/树用 UI 字体（不是等宽）', /\.tree \{[^}]*font-family:\s*var\(--ui\)/.test(pbScss))

// ---- 主题变量：文件徽标色四套主题齐 ----
check('主题/暗色档定义 --file-c-*',
  /--file-c-code/.test(tokens) && /--file-c-cfg/.test(tokens) && /--file-c-other/.test(tokens))
check('主题/浅色族另有一套 --file-c-*（不是只有暗色）',
  (tokens.match(/--file-c-code:/g) || []).length >= 2)

//   （上一轮那条「左侧 220px」指的是**左栏 rail**，本轮澄清后两者并存：rail 220 + 树列 220。）
// ---- 布局：左栏 rail 220px + 窄栏降级（上一轮那条，保留）----
check('布局/--side-w = 220px', /--side-w:\s*220px/.test(tokens))
check('布局/左栏是容器查询容器', /container-type:\s*inline-size/.test(railScss))
check('布局/窄栏隐藏「N 会话」（给项目名让位）',
  /@container \(max-width: 240px\)/.test(railScss) && /\.z-prj-n \{ display: none; \}/.test(railScss))
check('布局/项目行 hover 按钮绝对定位（不挤项目名）',
  /\.z-prj-acts \{[^}]*position:\s*absolute/.test(railScss))
check('布局/项目行是定位上下文（absolute 的按钮有参照）', /\.z-prj \{[^}]*position:\s*relative/.test(railScss))

// ---- 辅助区宽度：树 220px 之后，预览列要留得下 ----
check('宽度/辅助区默认 560px（树 220 + 预览 ~340）',
  /DEFAULT_W = 560/.test(auxWidth) && /useState\(560\)/.test(useAppState) && /--aux-w, 560px/.test(auxScss))
check('宽度/辅助区最小宽抬到 360px（280 会让预览只剩几十像素）',
  /MIN_W = 360/.test(auxWidth))
check('宽度/旧 localStorage 键作废（换版后按新默认宽起）',
  /memoc\.aux\.width\.v2/.test(auxWidth))
check('宽度/宽度口径抽进 hook（AuxPane 只做装配）',
  /useAuxWidth/.test(auxPane) && /from '\.\/useAuxWidth'/.test(auxPane)
  && !/pointerdown/.test(auxPane))
// 🔴 v1.34.0：CEF 里用 Win32 拉宽窗口时**视口变了却不派发 JS 的 resize 事件，
//    连 ResizeObserver 都不回调**（实测 innerWidth 900→1600，而两个计数都是 0）
//    ⇒ 只靠事件的话，辅助区会永远卡在启动时的宽度（预览列只剩一百多像素）。
//    ⇒ 必须有**轮询 innerWidth** 的兜底。
check('宽度/自适应有轮询兜底（CEF 不派发 resize 事件 ⇒ 只能轮询 innerWidth）',
  /setInterval/.test(auxWidth) && /window\.innerWidth === lastW/.test(auxWidth)
  && /clearInterval/.test(auxWidth))
// 🔴 v1.45.0：AuxBar 的函数超长拆分把页签抽成了 <AuxTab> 子组件；
// 🔴 2026-11-01：页签**清单与文案**已搬进 lib/auxTools.js（数据驱动），AuxBar 只按清单渲染
//    ⇒ 断言跟着真源走（清单一变，这里就红），产品行为不变。
const auxTools = await import('../src/lib/auxTools.js')
check('宽度/工具栏抽成子组件（AuxBar.jsx 按清单渲染页签 + 外部打开按钮）',
  /<AuxBar/.test(auxPane) && /<AuxTab/.test(auxBar)
  && ['browser', 'steps', 'feed', 'alert'].every((t) => auxTools.AUX_TOOLS.includes(t)))

// ---- Markdown 渲染层：搬到 zone/shared（对话正文 + 预览共用一份）----
check('共享/Markdown.jsx 在 zone/shared 下', fs.existsSync(path.join(webuiRoot, 'src/components/zone/shared/Markdown.jsx')))
// 🔴 对话正文的渲染已搬到 components/shared/ConvTimeline.jsx（col/Conv.jsx 只剩壳）⇒ 断言跟着真源走。
check('共享/对话正文从 zone/shared 引 Markdown',
  /from '\.\.\/zone\/shared\/Markdown'/.test(read('src/components/shared/ConvTimeline.jsx')))
check('共享/zone/col 下不再有 Markdown.jsx（避免两份实现）',
  !fs.existsSync(path.join(webuiRoot, 'src/components/zone/col/Markdown.jsx')))


// ---- v1.33.0 六项需求（场景模块）----
runV133(check)

// ---- v1.33.1 / v1.34.0（场景模块）----
runV134(check)

console.log(`\n== projbrowser.test: PASS ${pass} / FAIL ${fail} ==`)
if (fail) { console.log('失败项:'); failures.forEach(f => console.log('  - ' + f)) }
process.exit(fail ? 1 : 0)

//
// 分层定位：
//   · 本文件（L2，纯 Node）—— 锁**源码契约**：结构 / 样式 / 分发口径 / 布局数值。
//     按场景拆成三个文件（30KB 单文件红线）：
//       · projbrowser.test.mjs      —— 本文件：runner + 核心契约；
//       · projbrowser_v133.test.mjs —— v1.33.0 六项需求；
//       · projbrowser_v134.test.mjs —— v1.33.1 SVG 兜底 + v1.34.0 自动兼容/平移缩放。
//     共用的源码读取清单在 pb_sources.mjs。
//   · 真机行为（点目录真能展开、图片真能显示、markdown 真被渲染）由 L3
//     test/scripts/verify_projbrowser.py 把关（真 memoc.exe + CDP 真鼠标）。
//
// 用法：在 webui/ 下 `node e2e/projbrowser.test.mjs`
