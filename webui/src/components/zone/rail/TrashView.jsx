// TrashView.jsx — 被删会话的日志目录回收站（设计稿 §5.1 / §5.4）
// 🔴 缺口（如实）：**后端完全没有回收站能力** —— 删会话 = 直接删库里的六张表（session_store.cpp 的 purgeSession），不留可恢复副本、不产生 .trash 条目；删项目同样不进 .trash。
// ⇒ 按「界面不许说谎」的硬规矩：**不造假的回收站列表、不画按下去没反应的「清空」按钮**；本视图只把缺口摆在台面上，并列出后端要补的命令（list_trash / purge_trash / restore_trash）。
import Modal from '../overlays/Modal'
import { Icon } from '../shared/icons'

export default function TrashView({ open, onClose }) {
  return (
    <Modal
      open={open}
      title="回收站"
      subtitle="被删会话的日志目录（设计稿 §5.1 / §5.4）"
      onClose={onClose}
      width={560}
      footer={<button className="z-btn" onClick={onClose}>关闭</button>}
    >
      <div className="z-set-gap" role="alert">
        <b>回收站后端未实现</b>
        <span>
          删除会话/项目时，日志目录会被移进 <code>.trash</code>（后端已有该行为），但**没有命令**能
          列出回收站条目、统计体积或清空。故本页不展示列表、也不提供「清空」按钮
          —— 不给点了没反应的假控件。
        </span>
      </div>

      <div className="tr-need">
        <div className="tr-need-h"><Icon name="list" size={13} /> 接通本视图需要后端补 3 条命令</div>
        <ul className="tr-need-list">
          <li><code>list_trash</code> —— 列出 .trash 下条目（名称 / 路径 / 体积 / 文件数 / 删除时刻）</li>
          <li><code>purge_trash</code> —— 硬删回收站条目（单条 / 全清）</li>
          <li><code>restore_trash</code>（可选）—— 还原某条到原位置</li>
        </ul>
        <p className="z-set-note">
          设计稿要求的「列表 + 体积 + 清空（硬删，不再回收）」依赖前两条；三条齐了本页即可接线。
        </p>
      </div>
    </Modal>
  )
}
