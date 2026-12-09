// GeneralSettings.jsx — 设置对话框的「通用设置」页（6 组设置）
// 🔴 内容 / 文案 / 分组 schema / SweepButton / 错误横幅与 components/zone/overlays/SettingsModal.jsx 一致；本页只给内容 + 底部操作条。
// 持久化 = read_ui_config / write_ui_config（registry.db 的 base_config）：打开即读真值、只发改动键、读取失败才报错；颜色全走 CSS 变量。
import SweepButton from '../zone/rail/SweepButton'
import { useUiConfigForm } from './useUiConfigForm'
import { t } from '../../lib/i18n'
import { useI18n } from '../../lib/useI18n'

// 分组 schema：键名逐字取自设计稿 §5.5；文案走 i18n key（labelKey / titleKey / srcKey / noteKey）。
//   type: 'seg' 分段单选 / 'num' 数字 / 'text' 文本 / 'bool' 开关
const GROUPS = [
  {
    titleKey: 'settings.general.group.layout',
    srcKey: 'settings.general.src.ui',
    fields: [
      { key: 'ui.layout', labelKey: 'settings.general.field.layout', type: 'seg', options: ['studio', 'focus', 'compact'] },
      { key: 'ui.theme', labelKey: 'settings.general.field.theme', type: 'seg', options: ['dark', 'light'] },
      { key: 'ui.window_corner', labelKey: 'settings.general.field.window_corner', type: 'seg', options: ['round', 'square'], optionLabels: { round: '圆角', square: '直角' } },
      { key: 'ui.language', labelKey: 'settings.general.field.language', type: 'seg', options: ['zh', 'en'], optionLabels: { zh: '中文', en: 'English' } },
      { key: 'ui.z3_split', labelKey: 'settings.general.field.z3_split', type: 'num', min: 20, max: 90 },
      { key: 'ui.rail_width', labelKey: 'settings.general.field.rail_width', type: 'num', min: 180, max: 420 },
      { key: 'ui.viewer_font_px', labelKey: 'settings.general.field.viewer_font_px', type: 'num', min: 13.5, max: 32, step: 0.5 },
    ],
    noteKey: 'settings.general.note.layout',
  },
  {
    titleKey: 'settings.general.group.logs',
    srcKey: 'settings.general.src.logs',
    fields: [
      { key: 'logs.trace', label: 'trace', type: 'bool' },
      { key: 'logs.tool', label: 'tool', type: 'bool' },
      { key: 'logs.request', label: 'request', type: 'bool' },
      { key: 'logs.response', label: 'response', type: 'bool' },
      { key: 'logs.content', label: 'content', type: 'bool' },
      { key: 'logs.msg', label: 'msg', type: 'bool' },
      { key: 'logs.loop', label: 'loop', type: 'bool' },
      { key: 'logs.warn', label: 'warn', type: 'bool' },
    ],
    noteKey: 'settings.general.note.logs',
  },
  {
    titleKey: 'settings.general.group.retention',
    srcKey: 'settings.general.src.retention',
    fields: [
      { key: 'retention.session_days', labelKey: 'settings.general.field.session_days', type: 'num', min: 0, max: 3650 },
      { key: 'retention.log_days', labelKey: 'settings.general.field.log_days', type: 'num', min: 0, max: 3650 },
      { key: 'retention.orphan_log_days', labelKey: 'settings.general.field.orphan_log_days', type: 'num', min: 0, max: 3650 },
    ],
    // 设计稿 §5.5：旁边给「立即清扫」按钮（显示预计删除条数与体积后再执行）。
    // 后端无「预估」接口 ⇒ 改为两步确认 + 扫完回报真实条数（见 SweepButton）。
    sweep: true,
    noteKey: 'settings.general.note.retention',
  },
  {
    titleKey: 'settings.general.group.concurrency',
    srcKey: 'settings.general.src.concurrency',
    fields: [
      { key: 'session.max_running', labelKey: 'settings.general.field.max_running', type: 'num', min: 1, max: 64 },
    ],
    noteKey: 'settings.general.note.concurrency',
  },
  {
    titleKey: 'settings.general.group.events',
    srcKey: 'settings.general.src.events',
    fields: [
      { key: 'events.prefer', labelKey: 'settings.general.field.events_prefer', type: 'seg', options: ['auto', 'bridge', 'sse'] },
      { key: 'events.fallback_ms', labelKey: 'settings.general.field.events_fallback_ms', type: 'num', min: 0, max: 60000 },
    ],
    noteKey: 'settings.general.note.events',
  },
]

// 🔴 storage.root 是自举参数：数据根目录决定 registry.db 在哪，不能住在它自己打开的库里。
//    覆盖手段 = 环境变量 MEMOC_STORAGE_ROOT（默认 <exeDir>\workspace，见 src/storage/paths.h）。

// ---- Control 的四种形态（按 type 拆开，JSX 逐字保留）----

function SegControl({ field, value, onChange, disabled }) {
  const label = field.labelKey ? t(field.labelKey) : field.label
  return (
    <div className="z-seg" role="radiogroup" aria-label={label}>
      {field.options.map((o) => (
        <button
          key={o}
          role="radio"
          aria-checked={value === o}
          className={value === o ? 'on' : ''}
          disabled={disabled}
          onClick={() => onChange(o)}
        >
          {field.optionLabels ? (field.optionLabels[o] || o) : o}
        </button>
      ))}
    </div>
  )
}

function BoolControl({ field, value, onChange, disabled }) {
  return (
    <button
      role="switch"
      aria-checked={!!value}
      className={`z-btn${value ? ' primary' : ''}`}
      disabled={disabled}
      onClick={() => onChange(!value)}
    >
      {value ? '开' : '关'}
    </button>
  )
}

function NumControl({ field, value, onChange, disabled }) {
  const label = field.labelKey ? t(field.labelKey) : field.label
  return (
    <input
      type="number"
      className="z-num"
      value={value ?? ''}
      min={field.min}
      max={field.max}
      step={field.step}
      disabled={disabled}
      aria-label={label}
      onChange={(e) => onChange(e.target.value === '' ? '' : Number(e.target.value))}
    />
  )
}

function TextControl({ field, value, onChange, disabled }) {
  const label = field.labelKey ? t(field.labelKey) : field.label
  return (
    <input
      type="text"
      className="z-num"
      value={value ?? ''}
      placeholder={field.placeholder || ''}
      disabled={disabled}
      aria-label={label}
      onChange={(e) => onChange(e.target.value)}
    />
  )
}

function Control({ field, value, onChange, disabled }) {
  if (field.type === 'seg') return <SegControl field={field} value={value} onChange={onChange} disabled={disabled} />
  if (field.type === 'bool') return <BoolControl field={field} value={value} onChange={onChange} disabled={disabled} />
  if (field.type === 'num') return <NumControl field={field} value={value} onChange={onChange} disabled={disabled} />
  return <TextControl field={field} value={value} onChange={onChange} disabled={disabled} />
}

// ---- 页内各块 ----

/** 读取失败横幅（如 dev 预览无桥）：可见、可重试，不静默。真实桌面壳内正常时不会出现。 */
function LoadErrorBanner({ loadErr, loading, onRetry }) {
  return (
    <div className="z-set-gap" role="alert">
      <b>{t('settings.general.load_err_title')}</b>
      <span>{t('settings.general.load_err_body', { cmd: 'read_ui_config', err: loadErr })}</span>
      <span className="z-set-gap-hint">{t('settings.general.load_err_hint')}</span>
      <button className="z-btn" onClick={onRetry} disabled={loading}>
        {loading ? t('settings.general.retrying') : t('settings.general.retry')}
      </button>
    </div>
  )
}

/** 主题：唯一无需后端、真实热应用的一组 */
function ThemeGroup({ theme, onThemeChange }) {
  return (
    <div className="z-set-group">
      <div className="z-set-h">
        {t('settings.general.theme.title')}
        <span className="z-set-src">{t('settings.general.theme.src')}</span>
      </div>
      <div className="z-seg" role="radiogroup" aria-label={t('settings.general.theme.title')}>
        <button role="radio" aria-checked={theme === 'dark'} className={theme === 'dark' ? 'on' : ''}
          onClick={() => onThemeChange && onThemeChange('dark')}>{t('settings.general.theme.dark')}</button>
        <button role="radio" aria-checked={theme === 'light'} className={theme === 'light' ? 'on' : ''}
          onClick={() => onThemeChange && onThemeChange('light')}>{t('settings.general.theme.light')}</button>
      </div>
      <p className="z-set-note">{t('settings.general.theme.note')}</p>
    </div>
  )
}

function ConfigGroup({ group, ready, local, onField }) {
  const title = group.titleKey ? t(group.titleKey) : group.title
  return (
    <div className="z-set-group">
      <div className="z-set-h">
        {title}
        <span className="z-set-src">{group.srcKey ? t(group.srcKey) : group.src}{ready ? '' : ' · 读不到配置'}</span>
      </div>
      <ul className="z-set-list">
        {group.fields.map((f) => (
          <li className="z-set-row" key={f.key}>
            <span className="z-set-lb" title={f.key}>{f.labelKey ? t(f.labelKey) : f.label}</span>
            <Control field={f} value={local[f.key]} disabled={!ready}
              onChange={(v) => onField(f.key, v)} />
          </li>
        ))}
      </ul>
      {/* 保留期：立即清扫（后端 sweep_now 已落地 ⇒ 真扫，两步确认 + 回报真实删除条数） */}
      {group.sweep ? (
        <div className="z-set-act">
          <SweepButton label={t('settings.general.sweep')} />
        </div>
      ) : null}
      {group.noteKey || group.note ? <p className="z-set-note">{group.noteKey ? t(group.noteKey) : group.note}</p> : null}
    </div>
  )
}

function GeneralFooter({ ready, saving, dirty, saved, saveErr, onRestore, onSave, onClose }) {
  return (
    <div className="z-set-f">
      {saveErr ? <span className="z-set-err" role="alert">{t('settings.general.save_err', { err: saveErr })}</span>
        : saved ? <span className="z-set-ok">{t('settings.general.saved')}</span> : null}
      <span className="sp" />
      <button className="z-btn" onClick={onRestore} disabled={!ready || saving}>{t('settings.general.restore')}</button>
      <button className="z-btn primary" onClick={onSave} disabled={!ready || !dirty || saving}>
        {saving ? t('settings.general.saving') : t('settings.general.save')}
      </button>
      <button className="z-btn" onClick={onClose}>{t('settings.general.close')}</button>
    </div>
  )
}

export default function GeneralSettings({ theme = 'dark', onThemeChange, onClose }) {
  useI18n()
  const f = useUiConfigForm()
  return (
    <div className="sd-page">
      <div className="sd-page-scroll">
        <p className="z-modal-sub">{t('settings.general.sub')}</p>
        {f.loadErr ? (
          <LoadErrorBanner loadErr={f.loadErr} loading={f.loading} onRetry={f.load} />
        ) : null}
        <ThemeGroup theme={theme} onThemeChange={onThemeChange} />
        {GROUPS.map((g) => (
          <ConfigGroup key={g.titleKey} group={g} ready={f.ready} local={f.local} onField={f.setField} />
        ))}
      </div>
      <div className="sd-page-foot">
        <GeneralFooter
          ready={f.ready}
          saving={f.saving}
          dirty={f.dirty}
          saved={f.saved}
          saveErr={f.saveErr}
          onRestore={f.restoreDefaults}
          onSave={f.save}
          onClose={onClose}
        />
      </div>
    </div>
  )
}
