// settings/model 页共享常量
// 模型不分类（`category` 前后端与库都不存在）；能力不存独立开关：视觉 = `model_type === 'multimodal'` 派生（唯一事实源）。
// 🔴 颜色全走 memoc 的 CSS 变量，本文件**不出现 #rrggbb / rgba 硬编码**；model_type 与 src/uipc/model_cmd.h 同键。
export const MODEL_TYPE_OPTIONS = [
  { value: 'text',       label: '文本' },
  { value: 'reasoning',  label: '推理' },
  { value: 'multimodal', label: '多模态（可识图）' },
  { value: 'code',       label: '代码' },
  { value: 'embedding',  label: '向量' },
]

// ---------- 上下文窗口 / 最大输出 tag 快选 ----------
// 编辑表单里的 tag 一键点选（点中 = 直接把数值写进对应输入框）。
// 🔴 数值是**token 数**（64K=65536），与后端 context_window / max_output 的单位一致。
// `1M` 用 1048576（2^20）：模型供应商的「1M 上下文」通指 1048576 token。
export const CONTEXT_WINDOW_TAGS = [
  { label: '64K',  value: 65536 },
  { label: '128K', value: 131072 },
  { label: '256K', value: 262144 },
  { label: '512K', value: 524288 },
  { label: '1M',   value: 1048576 },
]

export const MAX_OUTPUT_TAGS = [
  { label: '32K',  value: 32768 },
  { label: '64K',  value: 65536 },
  { label: '128K', value: 131072 },
  { label: '256K', value: 262144 },
]

// ---------- 模型类型的显示徽章 ----------
// 列表行的类型角标（class 挂 styles/settings.scss 的 .mt-* 规则）；
// `multimodal` 额外提示可识图（视觉能力从此派生，无独立开关）。
export const MODEL_TYPE_BADGE = {
  text:       { label: '文本', cls: 'mt-text' },
  reasoning:  { label: '推理', cls: 'mt-reasoning' },
  multimodal: { label: '多模态·识图', cls: 'mt-multimodal' },
  code:       { label: '代码', cls: 'mt-code' },
  embedding:  { label: '向量', cls: 'mt-embedding' },
}

export function modelTypeBadge(type) {
  return MODEL_TYPE_BADGE[type] || MODEL_TYPE_BADGE.text
}

// ---------- 供应商图标配色（ProviderSidebar / TemplatePickerDialog / ProviderFormFields 用） ----------
// 🔴 消费方取 `iconStyle.bg` / `iconStyle.color`（勿改字段名，3 处调用点同口径）。
// memoc 没有 8 套独立色 ⇒ 按 5 档循环分配（custom 兜底）。
export const ICON_COLORS = {
  deepseek:   { bg: 'var(--accent-soft)',  color: 'var(--accent-ink)' },
  openai:     { bg: 'var(--ok-soft)',      color: 'var(--ok)' },
  claude:     { bg: 'var(--warn-soft)',    color: 'var(--warn)' },
  minimax:    { bg: 'var(--danger-soft)',  color: 'var(--danger)' },
  volcengine: { bg: 'var(--panel-sunken)', color: 'var(--ink-1)' },
  bailian:    { bg: 'var(--accent-soft)',  color: 'var(--accent-ink)' },
  opencode:   { bg: 'var(--accent-soft)',  color: 'var(--accent)' },
  mimo:       { bg: 'var(--warn-soft)',    color: 'var(--warn-ink)' },
  custom:     { bg: 'var(--panel-sunken)', color: 'var(--ink-2)' },
}

export function getIconStyle(name) {
  return ICON_COLORS[name] ?? ICON_COLORS.custom
}

// ---------- 供应商表单的常用端点候选（ProviderFormFields 用） ----------
export const COMMON_ENDPOINTS = [
  '/chat/completions',
  '/v1/chat/completions',
  '/v1/responses',
  '/v1/messages',
  '/v1/embeddings',
]

/**
 * 供应商模板预设
 *
 * 每个模板带 1~N 个 plan（按量计费 / Coding Plan / …），plan 决定 base_url 与
 * 该 plan 自带的端点清单。选模板时取 `plans[0]` 作为默认值。
 */
export const PROVIDER_TEMPLATES = [
  {
    name: 'custom', display_name: '自定义', icon: '+', api_format: 'chat_completions',
    plans: [{
      plan_type: 'custom', plan_label: '自定义配置', base_url: '', api_type: 'openai',
      endpoints: [
        { path: '/v1/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1 },
        { path: '/v1/responses', label: 'Responses API', api_type: 'openai', is_default: 0 },
        { path: '/v1/messages', label: 'Messages API (Anthropic)', api_type: 'anthropic', is_default: 0 },
      ],
    }],
  },
  {
    name: 'deepseek', display_name: '深度求索', icon: 'DS', api_format: 'chat_completions',
    plans: [{
      plan_type: 'api', plan_label: '按量计费', base_url: 'https://api.deepseek.com', api_type: 'openai',
      endpoints: [
        { path: '/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
        { path: '/anthropic/v1/messages', label: 'Anthropic Messages', api_type: 'anthropic', is_default: 0 },
      ],
    }],
  },
  {
    name: 'openai', display_name: 'OpenAI', icon: 'OA', api_format: 'chat_completions',
    plans: [{
      plan_type: 'api', plan_label: '按量计费', base_url: 'https://api.openai.com/v1', api_type: 'openai',
      endpoints: [
        { path: '/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1 },
        { path: '/responses', label: 'Responses API', api_type: 'openai', is_default: 0 },
      ],
    }],
  },
  {
    name: 'claude', display_name: 'Anthropic Claude', icon: 'Cl', api_format: 'chat_completions',
    plans: [{
      plan_type: 'api', plan_label: '按量计费', base_url: 'https://api.anthropic.com', api_type: 'anthropic',
      endpoints: [
        { path: '/v1/messages', label: 'Messages API', api_type: 'anthropic', is_default: 1 },
      ],
    }],
  },
  {
    name: 'minimax', display_name: 'MiniMax', icon: 'MM', api_format: 'chat_completions',
    plans: [
      {
        // 🔴 base_url 不带 /v1：本 plan 同时挂 OpenAI 兼容（/v1/chat/completions）与
        //   Anthropic 兼容（/anthropic/v1/messages）两条路径，/v1 放进路径里才不会拼出
        //   `/v1/anthropic/v1/messages`（实测 404）。MiniMax 的 anthropic 端点是
        //   `https://api.minimaxi.com/anthropic/v1/messages`，/models 也在同一前缀下。
        plan_type: 'api_cn', plan_label: '按量计费（中国版）', base_url: 'https://api.minimaxi.com', api_type: 'openai',
        endpoints: [
          { path: '/v1/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
          { path: '/anthropic/v1/messages', label: 'Anthropic Messages API', api_type: 'anthropic', is_default: 0 },
        ],
      },
      {
        plan_type: 'api_intl', plan_label: '按量计费（国际版）', base_url: 'https://api.minimax.io', api_type: 'openai',
        endpoints: [
          { path: '/v1/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
          { path: '/anthropic/v1/messages', label: 'Anthropic Messages API', api_type: 'anthropic', is_default: 0 },
        ],
      },
      {
        plan_type: 'coding_plan', plan_label: 'Coding Plan（订阅制）', base_url: 'https://api.minimaxi.com', api_type: 'anthropic',
        endpoints: [
          { path: '/anthropic/v1/messages', label: 'Anthropic Messages API', api_type: 'anthropic', is_default: 1 },
        ],
      },
    ],
  },
  {
    name: 'volcengine', display_name: '火山方舟', icon: '火', api_format: 'chat_completions',
    plans: [
      {
        plan_type: 'api', plan_label: '按量计费', base_url: 'https://ark.cn-beijing.volces.com/api/v3', api_type: 'openai',
        endpoints: [
          { path: '/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1 },
          { path: '/responses', label: 'Responses API', api_type: 'openai', is_default: 0 },
        ],
      },
      {
        // 🔴 两套协议的 base 不同（官方文档逐字如此）：
        //   OpenAI 兼容 = .../api/coding/v3，Anthropic 兼容 = .../api/coding（**不带 /v3**）。
        //   本 plan 的 base 取 /api/coding，把 /v3 放进 OpenAI 那条路径里 ——
        //   否则 anthropic 会拼成 `/api/coding/v3/v1/messages`（版本段重复）。
        plan_type: 'coding_plan', plan_label: 'Coding Plan（个人订阅）', base_url: 'https://ark.cn-beijing.volces.com/api/coding', api_type: 'openai',
        endpoints: [
          { path: '/v3/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
          { path: '/v1/messages', label: 'Messages API (Anthropic)', api_type: 'anthropic', is_default: 0 },
        ],
      },
      {
        // Agent Plan 同构：OpenAI = .../api/plan/v3，Anthropic = .../api/plan
        plan_type: 'agent_plan', plan_label: 'Agent Plan（企业订阅）', base_url: 'https://ark.cn-beijing.volces.com/api/plan', api_type: 'openai',
        endpoints: [
          { path: '/v3/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
          { path: '/v1/messages', label: 'Messages API (Anthropic)', api_type: 'anthropic', is_default: 0 },
        ],
      },
    ],
  },
  {
    name: 'bailian', display_name: '阿里云百炼', icon: '百', api_format: 'chat_completions',
    plans: [
      {
        // 🔴 base_url 不带 /compatible-mode/v1：百炼的 OpenAI 兼容前缀与 Anthropic 前缀
        //   （/apps/anthropic）同在一个域名下，/compatible-mode/v1 放进路径里才不会拼出
        //   `/compatible-mode/v1/apps/anthropic/v1/messages`（实测 404）。
        //   官方文档：按量计费 = https://dashscope.aliyuncs.com/compatible-mode/v1
        plan_type: 'api', plan_label: '按量计费（华北2·北京）', base_url: 'https://dashscope.aliyuncs.com', api_type: 'openai',
        endpoints: [
          { path: '/compatible-mode/v1/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
          { path: '/compatible-mode/v1/embeddings', label: 'Embeddings', api_type: 'openai', is_default: 0 },
          { path: '/apps/anthropic/v1/messages', label: 'Messages API (Anthropic)', api_type: 'anthropic', is_default: 0 },
        ],
      },
      {
        // 🔴 Token Plan 与按量计费是**两个不同的域名 + 两套 key**，互不通用：
        //   Token Plan 的 key 是 sk-sp- 开头，只在 token-plan.*.maas.aliyuncs.com 有效；
        //   按量计费的 key 是 sk- 开头，只在 dashscope.aliyuncs.com 有效。
        //   混用 ⇒ 401/403，或「买了套餐却按量扣费」（官方文档逐字警告）。
        //   个人版 / 团队版共用这条 Base URL。
        plan_type: 'token_plan', plan_label: 'Token Plan（订阅制）', base_url: 'https://token-plan.cn-beijing.maas.aliyuncs.com', api_type: 'openai',
        endpoints: [
          { path: '/compatible-mode/v1/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
          { path: '/apps/anthropic/v1/messages', label: 'Messages API (Anthropic)', api_type: 'anthropic', is_default: 0 },
        ],
      },
    ],
  },
  {
    name: 'opencode', display_name: 'OpenCode', icon: 'OC', api_format: 'chat_completions',
    plans: [
      {
        // 🔴 base_url 不带 /v1，/v1 放进三条端点路径：本 plan 的 anthropic 端点是
        //   `/zen/v1/messages`。base 若写 `/zen/v1` 再拼 `/v1/messages` 就是
        //   `/zen/v1/v1/messages`（实测 404，假路径对照同为 404）。
        plan_type: 'zen', plan_label: 'Zen（按量计费）', base_url: 'https://opencode.ai/zen', api_type: 'openai',
        endpoints: [
          { path: '/v1/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1 },
          { path: '/v1/responses', label: 'Responses API', api_type: 'openai', is_default: 0 },
          { path: '/v1/messages', label: 'Messages API (Anthropic)', api_type: 'anthropic', is_default: 0 },
        ],
      },
      {
        plan_type: 'go', plan_label: 'Go（$10/月订阅）', base_url: 'https://opencode.ai/zen/go', api_type: 'openai',
        endpoints: [
          { path: '/v1/chat/completions', label: 'Chat Completions (OpenAI)', api_type: 'openai', is_default: 1 },
          { path: '/v1/responses', label: 'Responses API (OpenAI)', api_type: 'openai', is_default: 0 },
          { path: '/v1/messages', label: 'Messages API (Anthropic)', api_type: 'anthropic', is_default: 0 },
        ],
      },
    ],
  },
  {
    name: 'mimo', display_name: 'MiMo', icon: 'Mi', api_format: 'chat_completions',
    plans: [
      {
        plan_type: 'api', plan_label: '按量计费', base_url: 'https://api.xiaomimimo.com/v1', api_type: 'openai',
        endpoints: [
          { path: '/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1 },
          { path: '/responses', label: 'Responses API', api_type: 'openai', is_default: 0 },
        ],
      },
      {
        // 🔴 Token Plan（订阅制）与按量付费是**两个不同的域名**，key 也不通用：
        //   Token Plan 的 key 是 tp-/ttp- 开头，只在 token-plan-*.xiaomimimo.com 有效；
        //   按量付费是 sk- 开头，只在 api.xiaomimimo.com 有效。写错域名 ⇒ 一律 401
        //   "Invalid API Key"，但用户在界面上只会看到「拉取失败」，完全看不出是域名错了。
        plan_type: 'token_plan', plan_label: 'Token Plan（订阅制）', base_url: 'https://token-plan-cn.xiaomimimo.com/v1', api_type: 'openai',
        endpoints: [
          { path: '/chat/completions', label: 'Chat Completions', api_type: 'openai', is_default: 1 },
          { path: '/responses', label: 'Responses API', api_type: 'openai', is_default: 0 },
        ],
      },
    ],
  },
]

const normalizeBaseUrl = (v) => String(v ?? '').trim().replace(/\/+$/, '').toLowerCase()

/** Base URL → 模板 + 套餐：编辑已保存的供应商时回填套餐下拉，据它切通道。
 *  只按 Base URL 精确匹配（去尾斜杠、大小写不敏感）；匹配不到返回 null ⇒ 不显示套餐下拉，
 *  免得把别的套餐的端点写进当前供应商。 */
export function findTemplatePlan(baseUrl) {
  const target = normalizeBaseUrl(baseUrl)
  if (!target) return null
  for (const template of PROVIDER_TEMPLATES) {
    for (const plan of template.plans) {
      if (normalizeBaseUrl(plan.base_url) === target) return { template, plan }
    }
  }
  return null
}
