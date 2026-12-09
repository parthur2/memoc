// ModelManagement.jsx —— 设置对话框的「模型管理」页（左：供应商列表；右：配置表单 + 模型列表）
// 移植自 memochat 的 `settings/ModelManagement.tsx`：状态在 ./model/useModelState.js，动作在 ./model/modelActions.js，视图在 ./model/*.jsx —— 本文件只做组合。
// 🔴 数据来自 lib/providerApi.js 的 13 条命令；后端尚未完工 ⇒ 任何一步 ok:false 都会经 showToast 可见地报出来（见 modelActions.js）。
import ConfirmModal from '../zone/overlays/ConfirmModal'
import { createModelActions } from './model/modelActions'
import { useModelEdit, useModelSelection, useModelUi, useProviderForm, useProviderList } from './model/useModelState'
import { ModelEditDialog } from './model/ModelEditDialog'
import { ProviderSidebar } from './model/ProviderSidebar'
import { ModelEmptyState, ProviderConfigForm, ProviderFooter, ProviderNotice } from './model/ProviderConfigView'
import { ProviderTemplateDialog } from './model/TemplatePickerDialog'

/** 三个浮层（模板选择 / 删除确认 / 编辑模型）：单独成组件以免主函数超 50 行 */
function ModelDialogs({ ctx, actions }) {
  const { ui, edit } = ctx
  const confirm = ui.confirm
  return (
    <>
      {ui.showTemplateDialog && (
        <ProviderTemplateDialog
          onClose={() => ui.setShowTemplateDialog(false)}
          onSelect={actions.selectTemplate}
        />
      )}
      {/* 删除供应商 / 删除模型的确认：modelActions 里以 await requestConfirm() 取用 */}
      <ConfirmModal
        open={Boolean(confirm)}
        title={confirm?.title || '确认删除'}
        message={confirm?.message || ''}
        confirmText={confirm?.confirmText || '删除'}
        onConfirm={() => ui.closeConfirm(true)}
        onClose={() => ui.closeConfirm(false)}
      />
      <ModelEditDialog
        target={edit.target}
        draft={edit.draft}
        saving={edit.saving}
        onPatch={edit.patchDraft}
        onClose={edit.closeEdit}
        onSubmit={actions.submitModelEdit}
      />
    </>
  )
}

export default function ModelManagement() {
  const list = useProviderList()
  const form = useProviderForm()
  const models = useModelSelection()
  const ui = useModelUi()
  const edit = useModelEdit()

  const ctx = { list, form, models, ui, edit }
  const actions = createModelActions(ctx)
  const editing = Boolean(list.editingProvider || form.template)

  return (
    <div className="sd-mm">
      <ProviderSidebar ctx={ctx} actions={actions} />
      <div className="sd-main">
        <div className="sd-main-scroll">
          {!editing && <ModelEmptyState onAdd={actions.addProvider} />}
          {editing && <ProviderConfigForm ctx={ctx} actions={actions} />}
        </div>
        {/* 「拉取模型 / 连接测试」的结果条：夹在滚动区与页脚之间 —— 滚动区里会被滚走，
            而这两个按钮一个在表单中、一个在页脚，结果必须两边都看得见。 */}
        {editing && <ProviderNotice notice={ui.notice} onClose={() => ui.setNotice(null)} />}
        {editing && (
          <ProviderFooter
            showDelete={Boolean(list.editingProvider)}
            onDelete={actions.deleteProvider}
            onTest={actions.testConnection}
            onSave={actions.save}
          />
        )}
      </div>
      <ModelDialogs ctx={ctx} actions={actions} />
    </div>
  )
}
