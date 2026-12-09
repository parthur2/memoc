// settings/model/endpointPath.js —— 端点路径（Base URL + 端点路径）的纯规则：无副作用，可脱离 React 单独跑单测
/** Base URL 合法性：空串不算错（保存时允许不填）；拼坏的现象只有「拉取失败」，用户看不出地址本身坏了。 */
export function baseUrlProblem(raw) {
  const v = String(raw ?? '').trim()
  if (!v) return ''
  const protocols = (v.match(/:\/\//g) || []).length
  if (protocols > 1) {
    return 'Base URL 里出现了多段地址（像是模板填过一次、又粘贴了一次）—— 只保留一段，形如 https://host/v1'
  }
  if (!/^https?:\/\/[^\s/]+/i.test(v)) return 'Base URL 必须以 http:// 或 https:// 开头，并带主机名'
  if (/\s/.test(v)) return 'Base URL 里不能有空格或换行'
  return ''
}

/**
 * Base URL + 端点路径 → 完整 URL。
 *
 * 只做一件归一化：去掉 Base URL 的尾随 `/`。**不做「自动补齐 /v1」这类猜测** ——
 * 猜错会让「地址写坏了」变成「看起来正常但请求 404」，比直接报错更难查。
 */
export function joinEndpoint(base, path) {
  const b = String(base ?? '').trim().replace(/\/+$/, '')
  const p = String(path ?? '').trim()
  if (!p) return b
  return b + (p.startsWith('/') ? p : '/' + p)
}

/**
 * 拼接结果的合法性（Base URL 与端点路径**都填了**才判）；判据统一为「整串里版本段出现 > 1 次」。
 * 🔴 本仓实测过的坏法：① Base URL 带 `/v1`、端点路径又写 `/v1/messages` ⇒ `/v1/v1/messages`；
 *   ② Base URL 带 `/v1`、端点路径是 `/anthropic/v1/messages` ⇒ `/v1/anthropic/v1/messages`（MiniMax 实测 404 —— 两个版本段**不相邻**）。
 */
export function endpointProblem(base, path) {
  if (!String(base ?? '').trim()) return ''
  const url = joinEndpoint(base, path)
  const versions = (url.match(/\/(?:v1|v3)\//gi) || []).length
  if (versions > 1) {
    return `Base URL 与端点路径都带了版本段，拼出来是 ${url}`
      + ' —— 只保留一处（Base URL 以 /v1 结尾时，端点路径从 /chat 开始写；'
      + '若该供应商的 Anthropic 接口在另一条前缀下，请把 Base URL 改成不带 /v1 的那一段）'
  }
  return ''
}

/** 当前表单里生效的端点路径（自定义优先） */
export function pathOf(form) {
  return form.useCustomEndpoint ? form.customEndpoint : form.selectedEndpoint
}

/** 端点全路径（Base URL + 端点路径） */
export function endpointOf(form) {
  return joinEndpoint(form.baseUrl, pathOf(form))
}

/**
 * 该落库的端点行：用户**实际选中的那条**（下拉 / 通用路径 / 自定义路径都算）= 默认端点。
 * 🔴 之前写的是「模板 plan 自带的端点清单」⇒ 用户选什么都不影响落库，自定义路径更是连行都没有。
 */
export function endpointRowsToSave(ctx) {
  const { form } = ctx
  const path = pathOf(form).trim()
  if (!path) return []
  const known = form.selectedPlan?.endpoints || []
  const saved = form.endpoints || []
  const hit = known.find((e) => e.path === path) || saved.find((e) => e.path === path)
  const rows = [{
    path,
    label: hit?.label || path,
    api_type: hit?.api_type || ctx.list.editingProvider?.api_type || 'openai',
    is_default: 1,
  }]
  for (const ep of known) {
    if (ep.path === path) continue
    rows.push({ path: ep.path, label: ep.label, api_type: ep.api_type, is_default: 0 })
  }
  return rows
}
