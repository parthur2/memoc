// pb_sources.mjs —— 「项目浏览」静态契约测试的**源码读取底座**（三个测试文件共用一份）。
// 🔴 为什么抽出来：契约测试按场景拆成三个文件后（30KB 单文件红线），
//    每个文件都要读同一批源码 ⇒ 读取清单只留**一份**，改路径时不会漏改某一个文件。
import fs from 'fs'
import path from 'path'
import { fileURLToPath } from 'url'

const here = path.dirname(fileURLToPath(import.meta.url))
export const webuiRoot = path.resolve(here, '..')
export const read = (rel) => fs.readFileSync(path.join(webuiRoot, rel), 'utf8')

// 去掉注释后再判「代码里还有没有老写法」—— 注释里提到老写法是**说明**，不是实现。
export const stripComments = (src) => src
  .replace(/\/\*[\s\S]*?\*\//g, '')
  .replace(/(^|[^:])\/\/.*$/gm, '$1')

// 源码清单（raw）+ 每个文件的**去注释**版本（xxxCode）。
export function loadSources() {
  const raw = {
    comp: read('src/components/zone/aside/ProjectBrowser.jsx'),
    hook: read('src/components/zone/aside/useProjectBrowser.js'),
    tree: read('src/components/zone/aside/PBTree.jsx'),
    prev: read('src/components/zone/aside/PBPreview.jsx'),
    lib: read('src/lib/pbFiles.js'),
    hl: read('src/lib/codeHighlight.js'),
    vfont: read('src/lib/viewerFont.js'),
    svgLib: read('src/lib/svgFallback.js'),
    mfix: read('src/lib/mermaidFix.js'),
    zpan: read('src/lib/zoomPan.js'),
    imgTools: read('src/components/zone/aside/PBImageTools.jsx'),
    imgViewer: read('src/components/zone/aside/PBImageViewer.jsx'),
    mermaidBlk: read('src/components/zone/shared/MermaidBlock.jsx'),
    mdJsx: read('src/components/zone/shared/Markdown.jsx'),
    genSet: read('src/components/settings/GeneralSettings.jsx'),
    pbScss: read('src/styles/bands/pb.scss'),
    mdScss: read('src/styles/bands/markdown.scss'),
    codehlScss: read('src/styles/bands/codehl.scss'),
    railScss: read('src/styles/zone/rail.scss'),
    tokens: read('src/styles/zone/tokens.scss'),
    auxPane: read('src/components/zone/aside/AuxPane.jsx'),
    auxWidth: read('src/components/zone/aside/useAuxWidth.js'),
    auxBar: read('src/components/zone/aside/AuxBar.jsx'),
    auxScss: read('src/styles/bands/auxarea.scss'),
    useAppState: read('src/app/useAppState.js'),
    bridgeFs: read('../src/midware/project/project_bridge_fs.cpp'),
    bridgeCpp: read('../src/midware/project/project_bridge.cpp'),
    uiCfg: read('../src/midware/config/ui_config.cpp'),
    cmdFiles: read('src/lib/projects/commandsFiles.js'),
  }
  const out = { ...raw }
  for (const k of Object.keys(raw)) out[k + 'Code'] = stripComments(raw[k])
  return out
}

// 类型判定（lib/pbFiles.js）：直接把纯函数模块**跑起来**验行为
// （字符串匹配只能验「写没写」，跑起来才验「对不对」）。
export const libApi = (() => {
  const src = read('src/lib/pbFiles.js').replace(/export\s+(function|const)\s/g, '$1 ')
  // eslint-disable-next-line no-new-func
  return new Function(src + '; return { previewKind, fileBadge, absOf, fileUrl, isDirEntry, extOf, looksBinary, langOf }')()
})()
