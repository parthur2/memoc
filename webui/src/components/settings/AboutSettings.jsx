// AboutSettings.jsx — 设置对话框的「关于」页
// 🔴 只写能核实的事实：后端没有「版本 / 构建时间 / 数据目录」这类命令 ⇒ 不编版本号与构建时间，缺口列在页面里。
// 菜单 id 'about' 来自 components/settings/menu.js（冻结的契约）。
import { t } from '../../lib/i18n'
import { useI18n } from '../../lib/useI18n'

const FACT_KEYS = [
  ['settings.about.fact.app', 'settings.about.fact.app.v'],
  ['settings.about.fact.frontend', 'settings.about.fact.frontend.v'],
  ['settings.about.fact.structure', 'settings.about.fact.structure.v'],
]

const GAP_KEYS = ['settings.about.gap.1', 'settings.about.gap.2', 'settings.about.gap.3']

export default function AboutSettings() {
  useI18n()
  return (
    <div className="sd-page">
      <div className="sd-page-scroll">
        <div className="sd-section-title">{t('settings.about.title')}</div>
        <ul className="sd-about-list">
          {FACT_KEYS.map(([k, v]) => (
            <li key={k}><span className="sd-about-k">{t(k)}</span><span className="sd-about-v">{t(v)}</span></li>
          ))}
        </ul>
        <div className="sd-section-title">{t('settings.about.gaps_title')}</div>
        <ul className="sd-about-gaps">
          {GAP_KEYS.map((g) => <li key={g}>{t(g)}</li>)}
        </ul>
      </div>
    </div>
  )
}
