// webui/src/lib/attachBlocks.js —— Composer 的引用块 / 附件块构造器与相关上限常量。
// 从 components/zone/col/Composer.jsx 拆出（单文件 30KB 红线）；块格式与 TUI 侧逐字同形是硬约束。
// 详细说明与需求追溯见 doc/development/2026-10-25_webui_lib_app_file_headers.md
export const REF_SEP_OPEN = '===== 文件内容开始 ====='
export const REF_SEP_CLOSE = '===== 文件内容结束 ====='

// 附件的字节上限：与后端 read_text_file 的默认 cap **同值**（64 KB），
// 这样「同一个文件走后端读」和「走本地读」截断口径一致，模型看到的块一样长。
export const ATTACH_READ_CAP = 64 * 1024

// 把读回的文件拼成「引用块」——框体（`[引用文件] ` 行与两条 ===== 分隔行）**逐字**对齐
// 🔴 `@` 引用那条路径**必须**保持 buildRefBlock 不动（TUI 逐字同形是硬约束）——
//    所以附件块另开一个 builder，只复用上面两条分隔行常量，不复用头部。
export function buildRefBlock(res) {
  // TUI 的 actions.cpp::buildFileRefPrompt，截断提示也取同一措辞（`…（已截断到 N KB）`），
  // 这样同一个文件在两端喂给模型的文本逐字相同。
  const path = (res && res.path) || ''
  const text = (res && res.text) || ''
  let s = `[引用文件] ${path}\n${REF_SEP_OPEN}\n${text}`
  if (res && res.truncated) {
    // 后端默认 cap 64 KB（见 project_bridge.cpp::cmdReadTextFile），故 N 通常是 64 —— 与 TUI 同值。
    const kb = Math.max(1, Math.round(((res && res.bytes) || 0) / 1024))
    s += `\n…（已截断到 ${kb} KB）`
  }
  s += `\n${REF_SEP_CLOSE}\n`
  return s
}

// 附件标签：<filelist src="绝对路径"></filelist>（后端收到后自己读文件：图片 base64 / 文本内联 / 超 10MB 截断）。
// 🔴 前端内联二进制会产生乱码（PNG 字节被当 UTF-8 解出来就是一屏「������」）。
export function buildFileListTag(path, type = '') {
  const t = type ? ` type="${type}"` : ''
  return `<filelist${t} src="${path}"></filelist>`
}

// 附件条数上限：一次提问要并入的文件块有大小，10 条是「够用又不至于把 prompt 撑爆」的口径；
// 超出直接丢弃并 toast（静默截断 = 界面说谎）。
export const MAX_ATTACH = 10

// 窄区阈值：会话区域 < 500px 时，cbar 里**带文字**的 chip（项目下拉 / 模型下拉 /
// 项目权限状态）一律降成图标模式 —— 不显示已选内容，点图标才弹下拉（用户口径）。
// 触发量取 .comp 本带宽度：它铺满会话列（.col）的内容宽度，故「本带 < 500」即「会话区域 < 500」。
export const NARROW_W = 500

// 图片张数上限：与附件同口径 10 张 —— 每张转 base64 后会进请求体
// （一张几 MB 的图编码后是几 MB 的 JSON），张数太多先撑爆的是请求体和首 token 延迟。
export const MAX_IMAGES = 10
