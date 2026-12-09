// settings/model/keyHostHint.js —— 「key 前缀 × Base URL 域名」配对检查（纯函数，无依赖，可单独单测）
// 401 时用户只看得到「拉取失败」，根因多半是套餐 key 配错了域名；百炼与 MiMo 都有
// 「按量 / Token Plan」两套 key + 两套域名，前缀又相近 ⇒ 必须按域名分开判，别把用户指错域名。

const BAILIAN_API_BASE = 'https://dashscope.aliyuncs.com'
const BAILIAN_TP_BASE = 'https://token-plan.cn-beijing.maas.aliyuncs.com'
const MIMO_API_BASE = 'https://api.xiaomimimo.com/v1'
const MIMO_TP_BASE = 'https://token-plan-cn.xiaomimimo.com/v1'

/** 百炼：sk-sp- 只配 Token Plan 集群，sk- 只配 dashscope 按量域名；返回让人照着改的一句话 */
function bailianKeyHint(k, u) {
  if (!/aliyuncs\.com/i.test(u)) return ''
  if (/^sk-sp-/.test(k) && /^https?:\/\/dashscope/i.test(u)) {
    return '你填的是 sk-sp- 开头的「Token Plan」key，域名却是按量计费的百炼域名 —— 两者不通用。'
      + `Token Plan 请把 Base URL 改成 ${BAILIAN_TP_BASE}。`
  }
  if (/^sk-(?!sp-)/.test(k) && /token-plan/i.test(u)) {
    return '你填的是 sk- 开头的「按量计费」key，域名却是 Token Plan（订阅制）集群 —— 两者不通用。'
      + `按量计费请把 Base URL 改成 ${BAILIAN_API_BASE}。`
  }
  return ''
}

/** MiMo：tp-/ttp- 只配 token-plan-cn，sk- 只配 api 按量域名；返回让人照着改的一句话 */
function mimoKeyHint(k, u) {
  if (/^sk-/.test(k) && /token-plan/i.test(u) && !/aliyuncs\.com/i.test(u)) {
    return '你填的是 sk- 开头的「按量付费」key，域名却是 Token Plan（订阅制）集群 —— 两者不通用。'
      + `按量付费请把 Base URL 改成 ${MIMO_API_BASE}。`
  }
  if (/^tt?p-/.test(k) && /(^|\/\/)api\.xiaomimimo\.com/i.test(u)) {
    return '你填的是 tp-/ttp- 开头的「Token Plan」key，域名却是按量付费的 api.xiaomimimo.com —— '
      + `Token Plan 请把 Base URL 改成 ${MIMO_TP_BASE}。`
  }
  return ''
}

/** 入口：表单里的 API Key + 回包里的实际请求地址 ⇒ 拼进提示条的建议（空串 = 没看出配对问题） */
export function keyHostHint(apiKey, url) {
  const k = String(apiKey || '').trim()
  const u = String(url || '')
  return bailianKeyHint(k, u) || mimoKeyHint(k, u)
}