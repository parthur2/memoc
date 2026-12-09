// projbrowser_v134.test.mjs —— 「项目浏览」v1.33.1（SVG 兜底）+ v1.34.0
// （mermaid 自动兼容 / 拖动平移 / 滚轮缩放）的静态契约。
//
import fs from 'fs'
import path from 'path'
import { libApi, loadSources, read, stripComments, webuiRoot } from './pb_sources.mjs'

// 动态 import 源码里的纯函数（.js 文件在 node 下会提示「按 ESM 重新解析」—— 静音它，别刷屏）。
process.removeAllListeners('warning')
const { fixMermaidSource } = await import('../src/lib/mermaidFix.js')
const { clampPan, clampZoom, zoomBy } = await import('../src/lib/zoomPan.js')

const {
  prev, hook, lib, svgLib, mfix, mfixCode, zpan, zpanCode, imgTools, imgViewer,
  mermaidBlk, pbScss, mdScss,
} = loadSources()


// 场景⑦：SVG 兜底渲染（用户 2026-10-21 报障：SVG 是不合法 XML ⇒ 浏览器整份拒收）。
function checkSvgFallback(check) {
  check('⑦SVG/兜底模块 lib/svgFallback.js 存在',
    fs.existsSync(path.join(webuiRoot, 'src/lib/svgFallback.js')))
  check('⑦SVG/严格 XML 解析失败后**退回容错解析**（HTML 解析器）',
    /image\/svg\+xml/.test(svgLib) && /text\/html/.test(svgLib)
    && /html\.querySelector\('svg'\)/.test(svgLib))
  check('⑦SVG/解析结果序列化成 data URL（继续交给 <img>，缩放/旋转/全屏不变）',
    /XMLSerializer/.test(svgLib) && /data:image\/svg\+xml/.test(svgLib))
  check('⑦SVG/清洗：去 script / foreignObject 等危险元素',
    /KILLER_TAGS/.test(svgLib) && /script/.test(svgLib) && /foreignObject/.test(svgLib))
  check('⑦SVG/清洗：去 on* 事件属性与外链引用（只留 # 开头）',
    /startsWith\('on'\)/.test(svgLib) && /URL_ATTRS/.test(svgLib))
  check('⑦SVG/解析失败时给出**可操作诊断**（行号列号 + 那一行源码）',
    /describeXmlError/.test(svgLib) && /line\\s\+\(\\d\+\)/.test(svgLib.replace(/\s+/g, ' '))
    && /errorLine/.test(svgLib))
  check('⑦SVG/hook 走兜底：SVG 读源码 → 解析 → 存 imgSrc',
    /isSvgName/.test(hook) && /resolveSvgSrc/.test(hook) && /loadSvgSource/.test(hook)
    && /'img\/svg'/.test(hook))
  check('⑦SVG/预览与全屏都优先用兜底 src（imgSrc），没有就退回 file:///',
    /state\.imgSrc \|\| fileUrl\(/.test(prev) && /state\.imgSrc \|\| fileUrl\(/.test(prev))
  check('⑦SVG/坏 SVG 的报错文案说清是 XML 问题并提示 & 要转义',
    /这个 SVG 打不开/.test(prev) && /amp;amp/.test(prev))
}

// 场景⑧a：v1.34.0 mermaid 自动兼容。
function checkMermaidAutoFix(check) {
  console.log('\n-- ⑧v1.34.0 mermaid自动兼容/拖动平移/滚轮缩放 --')
  check('⑧自动兼容/lib/mermaidFix.js 存在且导出 fixMermaidSource',
    fs.existsSync(path.join(webuiRoot, 'src/lib/mermaidFix.js'))
    && /export function fixMermaidSource/.test(mfix))
  const unsafeLine = (mfixCode.split('\n').find((l) => l.includes('const UNSAFE')) || '')
  check('⑧自动兼容/风险字符覆盖 [] () {} | "（这些会让 mermaid 词法器报错）',
    unsafeLine.includes('const UNSAFE')
    && ['(', ')', '[', ']', '{', '}', '|', '"'].every((c) => unsafeLine.includes(c)))
  check('⑧自动兼容/八种形状的开闭标记都认（方框/圆柱/体育场/圆/子程序/菱形/六边形/梯形）',
    ["'['", "'('", "'{'", "'>'", "'[('", "'(['", "'(('", "'[['", "'{{'", "'[/'"]
      .every((s) => mfix.includes('open: ' + s)))
  check('⑧自动兼容/改写口径 = 给标签内容加双引号（内容里的 " 转 #quot;）',
    mfix.includes("shape.open + '\"'") && mfix.includes('#quot;') && mfix.includes('shape.close'))
  check('⑧自动兼容/已加引号的标签不重复加（needsQuote 判首尾双引号）',
    /needsQuote/.test(mfix) && /startsWith\('"'\)/.test(mfix))
  check('⑧自动兼容/只在**第一次渲染失败后**才改写（合法 mermaid 一个字不动）',
    /catch/.test(mermaidBlk) && /fixMermaidSource/.test(mermaidBlk)
    && /renderMermaid/.test(mermaidBlk) && /if \(!fx\.fixed\) throw/.test(mermaidBlk))
  check('⑧自动兼容/改写后仍失败才如实报错（不吞错）',
    /mermaid 渲染失败/.test(mermaidBlk) && /setErr/.test(mermaidBlk))
  check('⑧自动兼容/渲染时 suppressErrorRendering（不让 mermaid 自己往页面塞错误图）',
    /suppressErrorRendering/.test(mermaidBlk))
  check('⑧自动兼容/改写成功给个「已自动兼容」提示（不装懂）',
    /已自动兼容/.test(mermaidBlk) && /md-mermaid-fix/.test(mermaidBlk))
}

// 场景⑧b：v1.34.0 拖动平移 + 滚轮缩放的接线与样式。
function checkZoomPanWiring(check) {
  check('⑧平移缩放/lib/zoomPan.js 存在且导出 useZoomPan',
    fs.existsSync(path.join(webuiRoot, 'src/lib/zoomPan.js'))
    && /export function useZoomPan/.test(zpan))
  check('⑧平移缩放/滚轮用**原生非 passive** 监听（React onWheel 是 passive ⇒ preventDefault 无效）',
    /addEventListener\('wheel'/.test(zpan) && /passive: false/.test(zpan)
    && /preventDefault\(\)/.test(zpan))
  check('⑧平移缩放/滚轮方向：上滚放大 / 下滚缩小',
    /deltaY < 0 \? 1 : -1/.test(zpan) && /zoomBy/.test(zpan))
  check('⑧平移缩放/拖动走 Pointer Events 并 preventDefault（不是选字）',
    /onPointerDown/.test(zpan) && /onPointerMove/.test(zpan) && /setPointerCapture/.test(zpan)
    && /e\.preventDefault\(\)/.test(zpan))
  check('⑧平移缩放/平移做边界钳制（不会把图拖到找不着）',
    /clampPan/.test(zpan) && /maxX/.test(zpan) && /maxY/.test(zpan))
  check('⑧平移缩放/缩放档位是公共口径（0.1~8，步进 1.25）',
    /ZOOM_MIN = 0\.1/.test(zpan) && /ZOOM_MAX = 8/.test(zpan) && /ZOOM_STEP = 1\.25/.test(zpan))
  check('⑧平移缩放/mermaid 图接上：attachRef + bind + transform',
    /useZoomPan/.test(mermaidBlk) && /zp\.attachRef/.test(mermaidBlk)
    && /zp\.bind/.test(mermaidBlk) && /zp\.transform\(\)/.test(mermaidBlk))
  check('⑧平移缩放/内联图片接上：attachRef + bind + transform（平移在缩放之前）',
    /useZoomPan/.test(prev) && /zp\.attachRef/.test(prev) && /zp\.bind/.test(prev)
    && /zp\.transform\(`rotate/.test(prev))
  check('⑧平移缩放/全屏查看器接上（与文件头共用同一份 zoom/pan）',
    /useZoomPan/.test(imgViewer) && /zp\.attachRef/.test(imgViewer) && /zp\.bind/.test(imgViewer)
    && /onPan/.test(imgViewer) && /pan/.test(prev))
  check('⑧平移缩放/拖动过就不触发「点击进全屏」（拖 ≠ 点）',
    /consumeDrag/.test(prev) && /consumeDrag/.test(imgViewer))
  check('⑧平移缩放/样式：user-select:none（按住拖的是图不是选字）+ grab 光标 + dragging 变 grabbing',
    /user-select:\s*none/.test(pbScss) && /cursor:grab/.test(pbScss) && /grabbing/.test(pbScss)
    && /user-select:\s*none/.test(mdScss) && /cursor:grab/.test(mdScss) && /grabbing/.test(mdScss))
  check('⑧平移缩放/触摸也能拖（touch-action:none）',
    /touch-action:\s*none/.test(pbScss) && /touch-action:\s*none/.test(mdScss))
}

// 场景⑧c：纯函数**真跑**（不是字符串匹配）。
function checkPureFunctionBehavior(check) {
  console.log('\n-- ⑧b 纯函数行为（真跑一遍） --')
  // 用户 2026-10-22 报障的那份 md 里的 mermaid（标签里有 Rust 属性宏 #[path]）。
  const USER_MMD = [
    'graph TD',
    '    M[入口 isolation_probe.rs：模块文档 + #[path] mod 声明 + pub use + main] --> A[args.rs 参数解析与 probe 页启动校验]',
    '    A --> D[desktop.rs 步骤1~3：建用户桌面/启动目标/等窗口，步骤7清理]',
  ].join('\n')
  const fxUser = fixMermaidSource(USER_MMD)
  check('⑧b/用户那份 md 的 mermaid：只改 1 处标签（其余原样）', fxUser.fixed === 1)
  check('⑧b/用户那份 md 的 mermaid：坏标签被加上双引号（内容里的方括号原样保留）',
    fxUser.code.includes('M["入口 isolation_probe.rs：模块文档 + #[path] mod 声明 + pub use + main"]'))
  check('⑧b/用户那份 md 的 mermaid：好标签一个都没动',
    fxUser.code.includes('A[args.rs 参数解析与 probe 页启动校验]')
    && fxUser.code.includes('D[desktop.rs 步骤1~3：建用户桌面/启动目标/等窗口，步骤7清理]'))
  check('⑧b/合法 mermaid 一个字都不动（零回归）',
    fixMermaidSource('graph TD\n  A[普通中文] --> B[x]').fixed === 0)
  check('⑧b/已经加过引号的标签不重复加',
    fixMermaidSource('graph TD\n  A["已经是引号"]').fixed === 0)
  check('⑧b/八种形状都认（各改 1 处，且内容被加引号）',
    ['A[x(y)]', 'A[(x(y))]', 'A([x(y)])', 'A((x(y)))', 'A[[x(y)]]', 'A{x(y)}', 'A{{x(y)}}', 'A[/x(y)/]']
      .every((s) => {
        const r = fixMermaidSource(`graph TD\n  ${s}`)
        return r.fixed === 1 && r.code.includes('"x(y)"')
      }))
  check('⑧b/内容里的双引号转成 mermaid 的 #quot;',
    fixMermaidSource('graph TD\n  A[说 "hi"]').code.includes('#quot;'))
  check('⑧b/竖线 / 圆括号 / 花括号 这些风险字符都会触发改写',
    fixMermaidSource('graph TD\n  A[a|b]').fixed === 1
    && fixMermaidSource('graph TD\n  A[foo()]').fixed === 1
    && fixMermaidSource('graph TD\n  A[{a}]').fixed === 1)
  check('⑧b/箭头里的 > 不是标签（不会误改）',
    fixMermaidSource('graph TD\n  A[x] --> B[y]').fixed === 0)
  check('⑧b/zoomBy：放大 ×1.25 / 缩小 ÷1.25，且被上下限钳住',
    zoomBy(1, 1) === 1.25 && zoomBy(1, -1) === 0.8 && zoomBy(8, 1) === 8 && zoomBy(0.1, -1) === 0.1)
  check('⑧b/clampZoom：非法值退回 100%，超界钳到上下限',
    clampZoom(0) === 1 && clampZoom(-3) === 1 && clampZoom(NaN) === 1
    && clampZoom(99) === 8 && clampZoom(0.01) === 0.1)
  check('⑧b/clampPan：没有元素时原样返回（不越界改写）',
    JSON.stringify(clampPan({ x: 5, y: 6 }, null, 2)) === JSON.stringify({ x: 5, y: 6 }))
}

export function run(check) {
  checkSvgFallback(check)
  checkMermaidAutoFix(check)
  checkZoomPanWiring(check)
  checkPureFunctionBehavior(check)
}
// 🔴 单独拆文件的原因：同上（30KB 单文件红线）⇒ 按「场景」切开。
// 用法：由 projbrowser.test.mjs 调用（不单独跑）。
