// projbrowser_v133.test.mjs —— 「项目浏览」v1.33.0 六项需求的静态契约
// （图片全屏+工具条 / mermaid / 多语言高亮 / 统一字号 / 文本可看 / 全项目搜索）。
//
import fs from 'fs'
import path from 'path'
import { libApi, loadSources, read, stripComments, webuiRoot } from './pb_sources.mjs'

const {
  comp, compCode, hook, hookCode, tree, treeCode, prev, prevCode, lib, libCode,
  hl, vfont, zpan, imgTools, imgViewer, mermaidBlk, mdJsx, genSet, pbScss, mdScss,
  codehlScss, railScss, tokens, auxPane, auxWidth, auxBar, auxScss, useAppState,
  bridgeFs, bridgeCpp, uiCfg, cmdFiles,
} = loadSources()

// ① 图片查看 + 点击全屏 + 工具条（放大/缩小/正反旋 90°/打开目录），全屏时屏幕中下方也有工具行
function checkImageTools(check) {
  // ---- ① 图片：扩展名覆盖 + 工具条 + 全屏查看器 ----
  check('①图片/扩展名覆盖 png/jpg/jpeg/gif/webp/bmp/ico/svg/avif/tif/tiff',
    ['.png', '.jpg', '.jpeg', '.gif', '.webp', '.bmp', '.ico', '.svg', '.avif', '.tif', '.tiff']
      .every((e) => lib.includes(`'${e}'`)))
  check('①图片/工具条组件 PBImageTools.jsx 存在（文件头 + 全屏两处复用）',
    fs.existsSync(path.join(webuiRoot, 'src/components/zone/aside/PBImageTools.jsx'))
    && /export default function PBImageTools/.test(imgTools))
  check('①图片/工具条含放大/缩小/正旋90°/反旋90°/打开目录 五个动作',
    /title="放大"/.test(imgTools) && /title="缩小"/.test(imgTools)
    && /title="顺时针旋转 90°"/.test(imgTools) && /title="逆时针旋转 90°"/.test(imgTools)
    && /title="在资源管理器中打开所在目录"/.test(imgTools))
  check('①图片/缩放步进与范围（0.1~8，步进 1.25）+ 旋转只走 90° 整数倍',
    /ZOOM_MIN = 0\.1/.test(zpan) && /ZOOM_MAX = 8/.test(zpan) && /ZOOM_STEP = 1\.25/.test(zpan)
    && /rotateBy[\s\S]{0,80}% 360/.test(imgTools))
  check('①图片/工具条挂在 pb-vh 那一行右侧（文件头里渲染 tools）',
    /<PreviewHead[\s\S]{0,400}\{tools\}/.test(prev) && /<PBImageTools/.test(prev))
  check('①图片/点击图片进全屏（pb-imgbox 点开 → PBImageViewer）',
    /className="pb-view pb-imgbox"/.test(prev) && /onOpenFull\(\)/.test(prev)
    && /<PBImageViewer/.test(prev) && /setFull\(true\)/.test(prev))
  check('①图片/全屏查看器是 fixed 覆盖层（inset:0 + 半透明底）',
    /\.pb-full \{[^}]*position:fixed[^}]*inset:0[^}]*background:rgba/s.test(pbScss))
  check('①图片/全屏工具行在**屏幕中下方**且居中（bottom + left 50% + translateX）',
    /\.pb-full-bar \{[^}]*position:fixed[^}]*left:50%[^}]*bottom:\s*\d+px[^}]*translateX\(-50%\)/s.test(pbScss))
  check('①图片/全屏工具行是半透明行（半透明底 + 模糊）',
    /\.pb-full-bar \{[^}]*background:rgba\([^)]*,\s*\.\d+\)[^}]*backdrop-filter/s.test(pbScss))
  check('①图片/全屏态也用同一套工具组件（big 形态）',
    /<PBImageTools[\s\S]{0,200}\n?\s*big/.test(imgViewer))
  check('①图片/全屏可 Esc 关闭 + 点背景关闭',
    /Escape/.test(imgViewer) && /onClick=\{onClose\}/.test(imgViewer))
  check('①图片/工具条按钮是图标按钮（Icon 组件，不是文字）',
    /<Icon name="zoomIn"/.test(imgTools) && /<Icon name="zoomOut"/.test(imgTools)
    && /<Icon name="rotateCW"/.test(imgTools) && /<Icon name="rotateCCW"/.test(imgTools))
  check('①图片/预览区光标是 zoom-in（提示可点开）', /\.pb-view\.pb-imgbox \{[^}]*cursor:zoom-in/s.test(pbScss))
  check('①图片/「打开所在目录」走后端 reveal_path（ShellExecuteW explore）',
    /revealPath\(/.test(prev) && /export async function revealPath/.test(cmdFiles)
    && /cmdRevealPath/.test(bridgeFs) && /ShellExecuteW/.test(bridgeFs))
  check('①图片/旋转奇数倍时宽高上限互换（旋转后仍完整可见）',
    /quarter \? '78%' : '92%'/.test(imgViewer) && /quarter \? '88%' : '78%'/.test(imgViewer))
}

// ② markdown 支持 mermaid（图形带 +- 缩放）
function checkMermaid(check) {
  // ---- ② mermaid ----
  check('②mermaid/组件 MermaidBlock.jsx 存在', fs.existsSync(path.join(webuiRoot, 'src/components/zone/shared/MermaidBlock.jsx')))
  check('②mermaid/mermaid 库**动态加载**（import(\'mermaid\')，不撑首屏 bundle）',
    /import\('mermaid'\)/.test(mermaidBlk) && !/^import mermaid from 'mermaid'/m.test(mermaidBlk))
  check('②mermaid/安全模式 strict + 不自动启动', /securityLevel:\s*'strict'/.test(mermaidBlk) && /startOnLoad:\s*false/.test(mermaidBlk))
  check('②mermaid/markdown 围栏 mermaid ⇒ 渲染成图（不是代码块）',
    /lang === 'mermaid'/.test(mdJsx) && /<MermaidBlock/.test(mdJsx))
  check('②mermaid/图上带 +/- 缩放与百分比', /md-mermaid-tools/.test(mermaidBlk)
    && /zoomIn/.test(mermaidBlk) && /zoomOut/.test(mermaidBlk) && /md-mermaid-pct/.test(mermaidBlk))
  check('②mermaid/渲染失败如实报错（不显示空白块）',
    /mermaid 渲染失败/.test(mermaidBlk) && /setErr/.test(mermaidBlk))
  check('②mermaid/样式齐（容器/工具条/画布）',
    /\.md-mermaid \{/.test(mdScss) && /\.md-mermaid-tools \{/.test(mdScss) && /\.md-mermaid-canvas \{/.test(mdScss))
}

// ③ 多语言代码高亮（c++/c/php/python/js/jsx/nodejs/c#/go/rust/mjs…）
function checkHighlight(check) {
  // ---- ③ 代码高亮 ----
  check('③高亮/用 highlight.js core（不是整包 386 语言）',
    /highlight\.js\/lib\/core/.test(hl) && !/from 'highlight\.js'\s*$/.test(hl))
  check('③高亮/用户点名的语言都注册了（c/cpp/csharp/js/ts/python/php/go/rust）',
    ['c', 'cpp', 'csharp', 'javascript', 'typescript', 'python', 'php', 'go', 'rust']
      .every((l) => new RegExp(`(^|[\\s{])${l}:`, 'm').test(hl)))
  check('③高亮/注册语言数 ≥ 40（覆盖常用语言与框架）',
    (hl.match(/^import lang\w+ from 'highlight\.js\/lib\/languages\//gm) || []).length >= 40,
    'count=%d' % (hl.match(/^import lang\w+ from 'highlight\.js\/lib\/languages\//gm) || []).length)
  check('③高亮/未注册语言返回 null（纯文本，不假装高亮）',
    /if \(!l \|\| !LANGS\[l\]\) return null/.test(hl) && /catch \(_\) \{\s*return null/.test(hl))
  check('③高亮/扩展名→语言映射（表驱动，不是 if 分支）',
    /LANG_BY_EXT/.test(lib) && /LANG_BY_NAME/.test(lib)
    && /'\.mjs': 'javascript'/.test(lib) && /'\.jsx': 'javascript'/.test(lib)
    && /'\.cs': 'csharp'/.test(lib) && /'\.php': 'php'/.test(lib)
    && /'\.rs': 'rust'/.test(lib) && /'\.go': 'go'/.test(lib))
  check('③高亮/行为：langOf 把用户点名的扩展名映射对',
    libApi.langOf('a.cpp') === 'cpp' && libApi.langOf('a.c') === 'c' && libApi.langOf('a.cs') === 'csharp'
    && libApi.langOf('a.py') === 'python' && libApi.langOf('a.php') === 'php'
    && libApi.langOf('a.js') === 'javascript' && libApi.langOf('a.jsx') === 'javascript'
    && libApi.langOf('a.mjs') === 'javascript' && libApi.langOf('a.go') === 'go'
    && libApi.langOf('a.rs') === 'rust' && libApi.langOf('a.ts') === 'typescript',
    JSON.stringify(['a.cpp', 'a.c', 'a.cs', 'a.py', 'a.php', 'a.js', 'a.jsx', 'a.mjs', 'a.go', 'a.rs', 'a.ts']
      .map((n) => libApi.langOf(n))))
  check('③高亮/代码视图两列：行号 gutter + hljs 代码体',
    /className="pb-gutter"/.test(prev) && /className="pb-code-body"/.test(prev)
    && /className="hljs"/.test(prev))
  check('③高亮/markdown 代码块也走高亮（别名归一化）',
    /MD_LANG_ALIAS/.test(mdJsx) && /normalizeMdLang/.test(mdJsx) && /className="hljs"/.test(mdJsx))
  check('③高亮/highlight.js 输出走 --code-* 主题变量（不引自带主题）',
    /\.hljs-keyword/.test(codehlScss) && /var\(--code-kw\)/.test(codehlScss))
  check('③高亮/--code-* 变量暗/浅两族各一份',
    (tokens.match(/--code-kw:/g) || []).length >= 2)
  // 正文不注入 HTML（只有代码块的高亮结果例外 —— 那是 highlight.js 已转义的安全输出）
  const mdNoUnsafe = stripComments(mdJsx).replace(/dangerouslySetInnerHTML=\{\{ __html: html \}\}/g, '')
  check('③高亮/正文仍不用 dangerouslySetInnerHTML（只有代码块用）',
    !/dangerouslySetInnerHTML/.test(mdNoUnsafe))
}

// ④ 查看区字号统一，最小号落 registry.db base_config，最小 13.5px
function checkViewerFont(check) {
  // ---- ④ 查看区统一字号（base_config，最小 13.5px）----
  check('④字号/真源是 base_config 的 ui.viewer_font_px（前端读）',
    /ui\.viewer_font_px/.test(vfont) && /readUiConfig/.test(vfont))
  check('④字号/下限 13.5px（钳位函数）',
    /VIEWER_FONT_MIN = 13\.5/.test(vfont)
    && /Math\.min\(VIEWER_FONT_MAX, Math\.max\(VIEWER_FONT_MIN, n\)\)/.test(vfont))
  check('④字号/写成 CSS 变量 --viewer-font（改一处全生效）',
    /setProperty\('--viewer-font'/.test(vfont))
  check('④字号/预览区样式统一走 var(--viewer-font)（不各自写死 px）',
    /\.pb-view \{[^}]*font-size:var\(--viewer-font, 13\.5px\)/s.test(pbScss)
    && /\.pb-view\.pb-md \{[^}]*font-size:var\(--viewer-font, 13\.5px\)/s.test(pbScss))
  check('④字号/后端 kKnownKeys 含 ui.viewer_font_px（否则写不进 base_config）',
    /"ui\.viewer_font_px"/.test(uiCfg) && /viewer_font_px/.test(uiCfg))
  check('④字号/默认 13.5 落前端默认表', /'ui\.viewer_font_px':\s*'13\.5'/.test(read('src/lib/uiconfig.js')))
  check('④字号/设置页可改（min 13.5 / max 32 / step 0.5）',
    /ui\.viewer_font_px/.test(genSet) && /min:\s*13\.5/.test(genSet) && /max:\s*32/.test(genSet)
    && /step:\s*0\.5/.test(genSet) && /step=\{field\.step\}/.test(genSet))
  check('④字号/启动时读一次并应用', /loadViewerFont\(\)/.test(read('src/app/useAppRuntime.js')))
}

// ⑤ 文本文件尽量可看（非二进制即可）
function checkTextPreview(check) {
  // ---- ⑤ 文本文件尽量可看 ----
  check('⑤文本/「能不能看」不再靠扩展名白名单（previewKind 只返回 image/markdown/text）',
    !/TEXT_EXTS/.test(lib) && !/NO_EXT_TEXT/.test(lib)
    && ['image', 'markdown', 'text'].every((k) => libApi.previewKind('a.' + k) !== 'binary'))
  check('⑤文本/按内容判二进制（looksBinary：NUL / U+FFFD / 控制字符）',
    /export function looksBinary/.test(lib) && /\\u0000/.test(lib) && /0xFFFD/.test(lib))
  check('⑤文本/行为：纯文本不判二进制、含 NUL 判二进制',
    libApi.looksBinary('hello\nworld') === false
    && libApi.looksBinary('') === false
    && libApi.looksBinary('a\u0000b') === true
    && libApi.looksBinary('ok\u0001\u0002\u0003\u0004\u0005\u0006\u0007\u0008\u0009\u000a') === true)
  check('⑤文本/判出二进制才提示不支持预览', /不支持预览/.test(prev) && /looksBinary\(state\.fileText\)/.test(prev))
}

// ⑥ 搜索框搜**整个项目**的文件（不是只搜已展开范围）
function checkProjectSearch(check) {
  // ---- ⑥ 搜索整个项目 ----
  check('⑥搜索/后端新增 search_project_files 命令并注册',
    /cmdSearchProjectFiles/.test(bridgeFs) && /"search_project_files"/.test(bridgeCpp)
    && /export async function searchProjectFiles/.test(cmdFiles))
  check('⑥搜索/后端跳过 node_modules/.git 等大目录',
    /"node_modules"/.test(bridgeFs) && /"\.git"/.test(bridgeFs))
  check('⑥搜索/后端有深度与条数上限（防扫爆）',
    /max_results/.test(bridgeFs) && /max_depth/.test(bridgeFs))
  check('⑥搜索/前端走全项目搜索（防抖 300ms）',
    /searchProjectFiles\(/.test(tree) && /setTimeout\(async \(\) =>/.test(tree) && /}, 300\)/.test(tree))
  check('⑥搜索/搜索态隐藏树（不两套结果混一起）', /q \? \(/.test(tree) && /: \(\s*<div className="tree">\{tree\}<\/div>/.test(tree))
  check('⑥搜索/命中行显示相对项目根的路径', /className="tpath"/.test(tree) && /\.tpath \{/.test(pbScss))
  check('⑥搜索/命中项可直接打开（按绝对路径，不依赖树已展开）',
    /onOpenPath=\{onOpenPath\}/.test(tree) && /const openPath = useCallback/.test(hook)
    && /readTextFile\(\{ projectId, path \}\)/.test(hook))
  check('⑥搜索/父组件把 projectId 与 onOpenPath 传给树列',
    // 🔴 v1.34.4 起父组件传的是**包装函数** onOpenPath（打开文件后还要收起窄档抽屉）
    //    ⇒ 契约跟着改成「传下去的确实包着 pb.openPath」，比原来锁得更紧。
    /<PBTree[\s\S]{0,400}projectId=\{projectId\}/.test(comp) && /onOpenPath=\{onOpenPath\}/.test(comp)
    && /const onOpenPath = useCallback/.test(comp) && /pb\.openPath\(/.test(comp))
}

// v1.33.0 新增 6 项需求（用户 2026-10-21 23:29）
export function run(check) {
  checkImageTools(check)
  checkMermaid(check)
  checkHighlight(check)
  checkViewerFont(check)
  checkTextPreview(check)
  checkProjectSearch(check)
}

// 🔴 单独拆文件的原因：主文件加完 v1.33.0 + v1.33.1 + v1.34.0 后超过 **30KB 上限**
//    （AGENTS.md 硬规则，test/scripts/scan_30kb.py 会报红）⇒ 按「场景」切开。
// 用法：由 projbrowser.test.mjs 调用（不单独跑）。
