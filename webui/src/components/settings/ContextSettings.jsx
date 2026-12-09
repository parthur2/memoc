// ContextSettings.jsx —— 设置对话框的「上下文」页（compress.yaml 编辑 + 压缩测试台）
// 🔴 ① 模板编辑：只改 compress.yaml 的 system / prompt 两段，保存后端会重载内部机制注册表 ⇒ 真实对话里的压缩**立刻**用新模板。
// ② 压缩测试台：素材口径与真实压缩**同源**（buildRoundMaterial，按 <roundlist> / <round id=N> 分块）⇒ 看到的就是真实压缩会发的那份。
import { useCompressConfig } from './useCompressConfig'
import { useCompressLab } from './useCompressLab'

function fmtBytes(n) {
  const v = Number(n) || 0
  if (v < 1024) return `${v} B`
  if (v < 1024 * 1024) return `${(v / 1024).toFixed(1)} KB`
  return `${(v / 1024 / 1024).toFixed(2)} MB`
}

function fmtMs(n) {
  const v = Number(n) || 0
  return v < 1000 ? `${v} ms` : `${(v / 1000).toFixed(1)} s`
}

/** 读取失败横幅：可见、可重试，不静默（拿不到真值就不假装可编辑） */
function LoadErrorBanner({ loadErr, loading, onRetry }) {
  return (
    <div className="z-set-gap" role="alert">
      <b>compress.yaml 读取失败</b>
      <span>读 <code>read_compress_config</code> 失败：{loadErr}</span>
      <span className="z-set-gap-hint">
        模板值来自 <code>compress.yaml</code>；读不到 ⇒ 控件置灰（不假装可编辑）。连通后自动可用。
      </span>
      <button className="z-btn" onClick={onRetry} disabled={loading}>
        {loading ? '重试中…' : '重试'}
      </button>
    </div>
  )
}

/** 压缩模板编辑：system / prompt 两段 + 占位符说明 */
function TemplateGroup({ cfg, system, prompt, ready, onEdit }) {
  return (
    <div className="z-set-group">
      <div className="z-set-h">
        压缩模板
        <span className="z-set-src">compress.yaml · 可编辑 system / prompt</span>
      </div>
      <label className="ctx-field">
        <span className="ctx-field-lb">system —— 压缩助手的角色与规则</span>
        <textarea
          className="ctx-ta"
          data-testid="ctx-system-ta"
          value={system}
          disabled={!ready}
          spellCheck={false}
          onChange={(e) => onEdit('system', e.target.value)}
        />
      </label>
      <label className="ctx-field">
        <span className="ctx-field-lb">prompt —— 发给内部模型的 user 消息</span>
        <textarea
          className="ctx-ta ctx-ta-tall"
          data-testid="ctx-prompt-ta"
          value={prompt}
          disabled={!ready}
          spellCheck={false}
          onChange={(e) => onEdit('prompt', e.target.value)}
        />
      </label>
      <p className="z-set-note">
        可用占位符：<code>{'{user_demand}'}</code>（用户当前需求）、
        <code>{'{tool_results}'}</code>（被压素材）。
        摘要长度要求写在 system 段里（30%-50%），不由代码计算。保存只改这两段，文件里的注释与其它参数原样保留。
      </p>
      {cfg && cfg.path ? <p className="z-set-note">配置文件：<code>{cfg.path}</code></p> : null}
    </div>
  )
}

/** 其它参数：只读展示（需求只放开 system / prompt 两段可编辑） */
function ParamGroup({ cfg }) {
  if (!cfg) return null
  const params = cfg.params || {}
  const rows = Object.keys(params).sort().map((k) => [k, params[k]])
  rows.push(['temperature', String(cfg.temperature)])
  return (
    <div className="z-set-group">
      <div className="z-set-h">其它参数<span className="z-set-src">compress.yaml · 只读</span></div>
      <ul className="z-set-list">
        {rows.map(([k, v]) => (
          <li className="z-set-row" key={k}>
            <span className="z-set-lb">{k}</span>
            <span className="z-set-key">{v}</span>
          </li>
        ))}
      </ul>
      <p className="z-set-note">
        压缩开关：{cfg.enabled ? '已开启' : '已关闭'}；
        触发压缩的上下文占用比例：{cfg.threshold_ratio}%
        <span className="z-set-gap-hint">（开关与比例在 registry.db 的 base_config「compress」段，不在 compress.yaml 里）</span>；
        全局默认模型（测试台不选模型时用它）：<code>{cfg.model || '未配置'}</code>。
      </p>
    </div>
  )
}

/** 模型下拉：选「用哪个模型跑这次压缩」（value = 模型行主键 mid） */
function LabModelSelect({ lab }) {
  return (
    <label className="ctx-field">
      <span className="ctx-field-lb">
        用哪个模型跑压缩（不同模型压缩效果差别很大；推理型模型会先烧输出预算，可能压不出摘要）
      </span>
      <select
        className="sd-select ctx-inp"
        data-testid="ctx-lab-model"
        value={lab.modelId || ''}
        disabled={lab.running || lab.models.length === 0}
        onChange={(e) => lab.setModelId(Number(e.target.value) || 0)}
      >
        {lab.models.length === 0 ? (
          <option value="">（读不到模型列表 ⇒ 用全局默认模型）</option>
        ) : null}
        {lab.models.map((m) => (
          <option key={m.mid} value={m.mid}>
            {m.display_name || m.model_id}
          </option>
        ))}
      </select>
    </label>
  )
}

/** 压缩测试台：选模型 → 输入上下文 → 跑一次压缩 → 看效果 */
function LabGroup({ lab }) {
  return (
    <div className="z-set-group">
      <div className="z-set-h">
        压缩测试台
        <span className="z-set-src">直接调上下文压缩 agent · 不落库</span>
      </div>
      <LabModelSelect lab={lab} />
      <label className="ctx-field">
        <span className="ctx-field-lb">要压缩的上下文内容（可粘「输入上下文」原文；普通文本会当成 1 轮）</span>
        <textarea
          className="ctx-ta ctx-ta-tall"
          data-testid="ctx-lab-input"
          value={lab.context}
          disabled={lab.running}
          spellCheck={false}
          placeholder="把要压缩的内容粘到这里（带 &lt;roundlist&gt; / &lt;round id=N&gt; 的原文最贴近真实压缩）"
          onChange={(e) => lab.setContext(e.target.value)}
        />
      </label>
      <label className="ctx-field">
        <span className="ctx-field-lb">用户当前需求（可选，对应 {'{user_demand}'}）</span>
        <input
          className="sd-input ctx-inp"
          data-testid="ctx-lab-demand"
          value={lab.demand}
          disabled={lab.running}
          placeholder="例：找出日志里报错的文件"
          onChange={(e) => lab.setDemand(e.target.value)}
        />
      </label>
      <div className="z-set-f">
        {lab.err ? <span className="z-set-err" role="alert">{lab.err}</span> : null}
        <span className="sp" />
        <button className="z-btn primary" data-testid="ctx-run" onClick={lab.run} disabled={lab.running}>
          {lab.running ? '压缩中…' : '开始压缩测试'}
        </button>
      </div>
      {lab.result ? <LabResult result={lab.result} /> : null}
    </div>
  )
}

/** 压缩结果：统计 + 摘要原文 + 发给 LLM 的 system / user + 模型思考 */
function LabResult({ result }) {
  const usage = result.usage || {}
  const empty = !result.summary
  const stats = [
    { k: '被压素材', v: fmtBytes(result.input_bytes) },
    { k: '摘要大小', v: fmtBytes(result.summary_bytes) },
    { k: '压缩后占比', v: `${(Number(result.summary_pct) || 0).toFixed(1)}%` },
    { k: '总耗时', v: fmtMs(result.latency_ms) },
    { k: '首字', v: fmtMs(result.ttft_ms) },
    { k: 'token', v: usage.valid ? String(usage.total_tokens) : '未上报' },
    { k: '结束原因', v: result.finish_reason || '未上报' },
  ]
  return (
    <div className="ctx-result">
      <div className="ctx-stats">
        {stats.map((s) => (
          <span className="ctx-stat" key={s.k}><b>{s.v}</b><i>{s.k}</i></span>
        ))}
      </div>
      {empty ? (
        <div className="z-set-err" role="alert" data-testid="ctx-lab-empty">
          本次**没有拿到摘要**（下面的原因说明了到底卡在哪一步）：调用本身成功了，但模型没给出正文。
        </div>
      ) : null}
      <div className="ctx-field">
        <span className="ctx-field-lb">压缩后的内容（摘要）</span>
        <pre className="ctx-pre">{result.summary || '(空)'}</pre>
      </div>
      <details className="ctx-det">
        <summary>发给 LLM 的 system</summary>
        <pre className="ctx-pre">{result.system || '(空)'}</pre>
      </details>
      <details className="ctx-det">
        <summary>发给 LLM 的 user（含被压素材）</summary>
        <pre className="ctx-pre">{result.user || '(空)'}</pre>
      </details>
      {result.think ? (
        <details className="ctx-det" open={empty}>
          <summary>模型的思考{empty ? '（有思考、没正文 ⇒ 就是它把输出预算吃光了）' : ''}</summary>
          <pre className="ctx-pre">{result.think}</pre>
        </details>
      ) : null}
    </div>
  )
}

export default function ContextSettings() {
  const c = useCompressConfig()
  const lab = useCompressLab()
  return (
    <div className="sd-page">
      <div className="sd-page-scroll">
        <p className="z-modal-sub">
          上下文压缩（compress.yaml）：可编辑 system / prompt，保存后立即对真实对话生效
        </p>
        {c.loadErr ? (
          <LoadErrorBanner loadErr={c.loadErr} loading={c.loading} onRetry={c.load} />
        ) : null}
        <TemplateGroup cfg={c.cfg} system={c.system} prompt={c.prompt} ready={c.ready} onEdit={c.edit} />
        <ParamGroup cfg={c.cfg} />
        <LabGroup lab={lab} />
      </div>
      <div className="sd-page-foot">
        <div className="z-set-f">
          {c.saveErr ? <span className="z-set-err" role="alert">保存失败：{c.saveErr}</span>
            : c.saved ? <span className="z-set-ok">已保存</span> : null}
          <span className="sp" />
          <button className="z-btn" data-testid="ctx-restore" onClick={c.restore} disabled={!c.ready || c.saving}>恢复出厂</button>
          <button className="z-btn primary" data-testid="ctx-save" onClick={c.save} disabled={!c.ready || !c.dirty || c.saving}>
            {c.saving ? '保存中…' : '保存'}
          </button>
        </div>
      </div>
    </div>
  )
}
