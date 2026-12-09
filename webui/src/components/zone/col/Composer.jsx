// Composer.jsx — Z5 Composer（待发队列面板 + 输入框 + 附件/图片 chip 行 + 引用 + 发送）。
// 数据真源：模型 chip = registry.db 模型库（model_ref 下发）；项目 chip = Rail 打开会话时带上的项目；附件 / 图片 = App 按会话持有的草稿。
// 🔴 未实现的入口一律 disabled + 标题写明，不给「按了没反应」的按钮；下拉 / chip / 底行按钮已拆到 ComposerXxx.jsx（单文件 30KB 红线）。
import { useEffect, useRef, useState } from 'react'
import PromptModal from '../overlays/PromptModal'
import { showToast } from '../../../lib/toast'
import ComposerChips from './ComposerChips'
import ComposerBar from './ComposerBar'
import ComposerModelMenu from './ComposerModelMenu'
import ComposerProjectMenu from './ComposerProjectMenu'
import MessageQueuePanel from './MessageQueuePanel'
import { useAttachPicker } from '../../../lib/useAttachPicker'
import { buildRefBlock, buildFileListTag, NARROW_W } from '../../../lib/attachBlocks'
import { buildPasteTab, decoratePastes, removePaste, pasteErrorToast } from '../../../lib/pasteTabs'

// 粘贴 tab 的条数上限（与附件同口径 10 条）。
export const MAX_PASTES = 10


// Composer 的本地状态：ref / 下拉开关 / 窄区测量 / 附件与图片选择器。
function useComposerState(props) {
  const { attachments, onAttachmentsChange, images, onImagesChange, onPickFiles } = props
  const ref = useRef(null)
  // 窄区图标模式的测量点（.comp 根）。用 ResizeObserver 盯**元素自身**而不是
  // window resize —— 拖中缝改辅助区宽度、切 compact 档都会改会话列宽度，
  // 只听 window 那条路会漏掉（用户拖中缝时下拉标签就变成截断文字）。
  const rootRef = useRef(null)
  const [narrow, setNarrow] = useState(false)
  const [refOpen, setRefOpen] = useState(false)
  const [refBusy, setRefBusy] = useState(false)
  // Z5 模型下拉：开关状态 + 外层 div（点空白处收起）。
  const [modelsOpen, setModelsOpen] = useState(false)
  const modelWrapRef = useRef(null)
  // 项目下拉 —— 与模型下拉同款交互（点空白收起 / 点 chip 开合）。
  const [projOpen, setProjOpen] = useState(false)
  const projWrapRef = useRef(null)
  // ---- 附件（需求②）----
  // attachments 是**受控 props**（App 按会话持有，见组件签名处注释）。每条形状：
  //   { id, name, path, size, file, stale }
  //   · path 有值 ⇒ 发送时走后端 read_text_file（64 KB cap + UTF-8 校验）；
  //   · file 有值 ⇒ 本地 File.slice 直读（拖入 / <input type=file> 的常态，原版 CEF 没有 File.path）；
  //   · stale=true ⇒ 从会话草稿恢复出来但当时没有路径 ⇒ 内容已无从恢复，只留文件名做提醒。
  // 发送期间读附件的互斥闸：Enter 与发送按钮两条路径都走 doSend，都吃这个状态，防重复点。
  // 附件 / 图片的选取（拖入 / 去重 / 封顶 / 原生对话框）—— 逻辑见 lib/useAttachPicker.js。
  const {
    dragging, fileInputRef, attBusy, setAttBusy,
    onDragEnter, onDragOver, onDragLeave, onDrop,
    addFiles, removeAttach, addImagePaths, pickNow, removeImage, pickAttachNow,
  } = useAttachPicker({ attachments, onAttachmentsChange, images, onImagesChange, onPickFiles })
  // ---- 图片 ----（受控 props：真实绝对路径数组，随 onSend(text, images) 整组上送，发送成功清空）
  return {
    ref, rootRef, narrow, setNarrow, refOpen, setRefOpen, refBusy, setRefBusy,
    modelsOpen, setModelsOpen, modelWrapRef, projOpen, setProjOpen, projWrapRef,
    dragging, fileInputRef, attBusy, setAttBusy,
    onDragEnter, onDragOver, onDragLeave, onDrop,
    addFiles, removeAttach, addImagePaths, pickNow, removeImage, pickAttachNow,
  }
}

// Composer 的两个副作用：点空白收起下拉 / 窄区图标模式的宽度测量。
function useComposerEffects(s) {
  const { modelsOpen, setModelsOpen, modelWrapRef, projOpen, setProjOpen, projWrapRef, rootRef, setNarrow } = s
  // 点「下拉以外」的地方收起（模型 + 项目两个下拉统一在这一处处理）。用 mousedown（早于 click）
  // 以避开「先 toggle 再被这里关掉」。
  useEffect(() => {
    if (!modelsOpen && !projOpen) return
    function onDocDown(e) {
      if (modelWrapRef.current && !modelWrapRef.current.contains(e.target)) setModelsOpen(false)
      if (projWrapRef.current && !projWrapRef.current.contains(e.target)) setProjOpen(false)
    }
    document.addEventListener('mousedown', onDocDown)
    return () => document.removeEventListener('mousedown', onDocDown)
  }, [modelsOpen, projOpen])

  // 窄区图标模式的宽度开关（NARROW_W = 500）。ResizeObserver 在挂载时先同步一次，
  // 之后任何改宽（窗口缩放 / 拖中缝 / 切档）都回调；宽度取 border-box 宽（含 .comp 的左右
  // padding），口径即「会话区域宽度」。
  useEffect(() => {
    const el = rootRef.current
    if (!el) return
    const sync = () => setNarrow(el.getBoundingClientRect().width < NARROW_W)
    sync()
    const ro = new ResizeObserver(sync)
    ro.observe(el)
    return () => ro.disconnect()
  }, [])
}

// Composer 的派生值：模型下拉 / 项目下拉的选中项。
function composerDerived(models, modelId, model, projectOptions, pendingProjectId) {
  const modelList = Array.isArray(models) ? models : []
  const picked = modelList.find((m) => m.id === modelId) || null
  // 有可选项时显示「选中的那个」；列表为空（没配模型）时退回单 chip，
  // 显示运行事件回传的模型名 —— 但它**可点**，点开模型配置去补模型（见下方 JSX）。
  const pickedLabel = picked ? picked.label : (model || '模型待定')

  // 项目下拉的选中项名。列表/选中异常时兜底「未指定项目」（草稿默认值）。
  const projOptions = Array.isArray(projectOptions) ? projectOptions : []
  const pickedProj = projOptions.find((o) => o.id === pendingProjectId) || null
  const pickedProjLabel = pickedProj ? pickedProj.name : '未指定项目'
  return { modelList, picked, pickedLabel, projOptions, pickedProj, pickedProjLabel, model }
}

  // Enter 发送 / Shift+Enter 换行（textarea 的 .cin 默认多行）。
  // 走 doSend 而不是直接 onSend：附件读回在发送前，两条路径必须行为一致。
  // 🔴 会话忙时**不拦**：发送 = 排进待发队列（不是没反应）。
function composerKeyActions(ctx) {
  const { attBusy, doSend } = ctx
  function keyDown(e) {
    if (e.key === 'Enter' && !e.shiftKey) {
      e.preventDefault()
      if (!attBusy) doSend()
    }
  }
  return { keyDown }
}

// 附件 + 粘贴 tab → 追加到正文后面的内容块。
// 附件走 <filelist src=...> 标签（后端自己读文件：图片 base64 / 文本内联 / 超 10MB 截断），
// 粘贴的图片 tab 走 type="img"；粘贴的文本 tab 原样带上（不编码）。
function buildExtraBlocks(attachments, pastes) {
  const parts = []
  for (const a of attachments || []) {
    if (a.path) parts.push(buildFileListTag(a.path))
  }
  for (const p of pastes || []) {
    if (p.kind === 'img' && p.path) parts.push(buildFileListTag(p.path, 'img'))
    else if (p.kind === 'text' && p.text) parts.push(`[粘贴文本]\n${p.text}`)
  }
  return parts
}

// 粘贴板动作：ctrl+v ⇒ 图片上传成文件（后端落 memoc/tmp/upfiles）/ 文本进 tab；× 掉 tab 按 id 移除。
// ctx.pastes / ctx.onPastesChange：App 按会话持有的粘贴 tab 列表（受控 props）。
function composerPasteActions(ctx) {
  const { pastes, onPastesChange } = ctx
  async function onPaste(e) {
    const data = e && e.clipboardData
    if (!data) return
    const hasImage = !!(data.items && Array.from(data.items).some((it) => it.type && it.type.indexOf('image/') === 0))
    const text = data.getData ? (data.getData('text/plain') || '') : ''
    if (!hasImage && !text.trim()) return
    e.preventDefault()
    try {
      const tab = await buildPasteTab(data)
      if (!tab) return
      const list = pastes || []
      if (list.length >= MAX_PASTES) {
        showToast(`粘贴内容最多 ${MAX_PASTES} 条，已忽略超出的部分`)
        return
      }
      onPastesChange(decoratePastes([...list, tab]))
    } catch (err) {
      pasteErrorToast(err)
    }
  }

  function onRemovePaste(id) {
    onPastesChange(removePaste(pastes || [], id))
  }
  return { onPaste, onRemovePaste }
}

// Composer 的动作集合：键盘 / 附件读取 / 发送 / 引用（互为依赖，按序拼装）。
function composerActions(base) {
  const send = composerSendActions(base)
  const key = composerKeyActions({ ...base, doSend: send.doSend })
  return { ...key, ...send, ...composerRefActions(base), ...composerPasteActions(base) }
}

// 发送的唯一入口（Enter 与发送按钮共用）。
//   · 图片：整组随 onSend 的第 2 参上送（**含空数组** —— C++ 是覆盖语义，空数组 = 显式清掉上一轮的图）。
//   · 附件 / 粘贴 tab：拼成 <filelist> 标签（图片）或文本块，接到 value 后面。
function composerSendActions(ctx) {
  const { attBusy, images, attachments, pastes, value, onSend, onImagesChange, onAttachmentsChange, onPastesChange } = ctx
  function doSend() {
    // 🔴 会话忙时**不拦**：发送 = 排进待发队列（App 侧 sendMessage 走排队分支）。
    if (attBusy) return
    const sendImages = images
    // stale 附件（从草稿恢复、当时没有绝对路径）内容已不可能拿到 —— 跳过并说出来，
    // 不让一条「读不出来」把整轮提问卡死，也不静默假装它被发送了。
    const usable = attachments.filter((a) => !a.stale && a.path)
    const skipped = attachments.length - usable.length
    if (skipped > 0) {
      showToast(`${skipped} 个附件没有文件路径（无法自动恢复内容），已跳过；需要的话请重新选择`)
    }
    let out = value
    for (const b of buildExtraBlocks(usable, pastes)) out = out ? `${out}\n\n${b}` : b
    // 没有正文也没有附件 ⇒ 不发空消息
    if (!out.trim()) return
    onSend(out, sendImages)
    onAttachmentsChange([])
    onImagesChange([])
    onPastesChange([])
  }
  return { doSend }
}

  // 确认路径 → 读文件 → 把引用块接到输入框末尾（不改用户已写的内容）。
  // 失败**必须**说出来（toast），否则就是「点了没反应」。
function composerRefActions(ctx) {
  const { onRefRead, value, onChange, setRefOpen, setRefBusy } = ctx
  async function confirmRef(path) {
    if (!onRefRead) { showToast('引用文件：当前上下文没有文件通道'); return }
    setRefBusy(true)
    try {
      const res = await onRefRead(path)
      const block = buildRefBlock(res)
      onChange(value ? `${value}\n${block}` : block)
      setRefOpen(false)
      showToast(`已引用 ${res.path}（${res.bytes} 字节${res.truncated ? '，已截断' : ''}）`)
    } catch (e) {
      showToast(`引用文件失败：${String((e && e.message) || e)}`)
    } finally {
      setRefBusy(false)
    }
  }
  return { confirmRef }
}

// Composer 的上下文：本地状态 + 派生值 + 外部 props（子组件只认这一个入口）。
// 🔴 props **整包**进 ctx（白名单只此一处 = 调用点那一个）：早前调用点与本函数各挑一遍字段，两边对不上
//    ⇒ ctx.onImagesChange 是 undefined ⇒ Enter 发送时「d is not a function」（真机 cef_app.log 里 7 次）。
function composerCtx(s, d, p) {
  const base = { ...s, ...d, ...p }
  return { ...base, ...composerActions(base) }
}

// Composer 根：待发队列面板 + 输入区 + 引用文件弹层。
// ref：窄区图标模式的测量点（ResizeObserver 盯本带宽度，见上方 NARROW_W 注释）。
function ComposerRoot(props) {
  const { ctx } = props
  return (
    <div className="comp" ref={ctx.rootRef} aria-label="Z5 Composer">
      {/* 待发消息队列面板（挂在 composer 上方、输入框之上）；队列为空 ⇒ 面板不渲染。 */}
      <MessageQueuePanel
        rows={ctx.queueRows}
        editId={ctx.queueEditId}
        onEdit={ctx.onQueueEdit}
        onInsert={ctx.onQueueInsert}
        onStopInsert={ctx.onQueueStopInsert}
        onDelete={ctx.onQueueDelete}
      />
      <ComposerBody ctx={ctx} />
      {/* 路径输入复用 Rail 那套 PromptModal（Modal 基座 / 焦点陷阱 / Esc 全一致），不另造弹层。 */}
      <PromptModal
        open={ctx.refOpen}
        title="引用文件"
        label="文件路径（绝对路径，或相对当前项目目录）"
        placeholder="例如 src/agent/core/agent.h"
        confirmText="引用"
        busy={ctx.refBusy}
        onConfirm={(path) => ctx.confirmRef(path)}
        onClose={() => ctx.setRefOpen(false)}
      />
    </div>
  )
}

// 输入区（可拖放）：编辑提示 + 输入框 + 附件 chip 行 + 底行按钮。
function ComposerBody(props) {
  const { ctx } = props
  return (
    <div
      className={`cbox${ctx.dragging ? ' drag' : ''}`}
      onDragEnter={ctx.onDragEnter}
      onDragOver={ctx.onDragOver}
      onDragLeave={ctx.onDragLeave}
      onDrop={ctx.onDrop}
    >
      {/* 正在编辑某个队列项：发送会**覆盖**那一条（不是新增一条）—— 提示放在输入框正上方。 */}
      <ComposerEditHint queueEditId={ctx.queueEditId} onCancel={ctx.onQueueCancelEdit} />
      {/* 正在中断…：后端取消是协作式的（要等当前那次模型往返收尾）⇒ 必须给反馈，
          否则用户以为没点上 ⇒ 反复点（现场：点完等半天没反应）。 */}
      <ComposerStopHint stopping={ctx.stopping} />
      <ComposerTextArea ctx={ctx} />
      {/* 已选附件 / 图片行 + 隐藏 file input —— 拆到 ComposerChips.jsx（单文件 30KB 红线）。 */}
      <ComposerChips
        attachments={ctx.attachments}
        images={ctx.images}
        pastes={decoratePastes(ctx.pastes)}
        attBusy={ctx.attBusy}
        onRemoveImage={ctx.removeImage}
        onRemoveAttach={ctx.removeAttach}
        onRemovePaste={ctx.onRemovePaste}
        fileInputRef={ctx.fileInputRef}
        onAddFiles={ctx.addFiles}
      />
      <ComposerBar
        narrow={ctx.narrow}
        disabled={ctx.disabled}
        busy={ctx.busy}
        stopping={ctx.stopping}
        attBusy={ctx.attBusy}
        refEnabled={!!ctx.onRefRead}
        onPickAttach={ctx.pickAttachNow}
        onPickImage={ctx.pickNow}
        onOpenRef={() => ctx.setRefOpen(true)}
        onStop={ctx.onStop}
        onSend={() => ctx.doSend()}
        projectMenu={<ComposerProjectMenuNode ctx={ctx} />}
        modelMenu={<ComposerModelMenuNode ctx={ctx} />}
      />
    </div>
  )
}

// 正在编辑队列项时的提示条（发送将覆盖那一条）。
function ComposerEditHint(props) {
  const { queueEditId, onCancel } = props
  if (!queueEditId) return null
  return (
    <div className="cedit">
      <span>正在编辑队列项 #{queueEditId}（发送将覆盖）</span>
      {onCancel ? (
        <button className="cedit-x" title="放弃这次编辑（队列项保持原样）" onClick={onCancel}>取消</button>
      ) : null}
    </div>
  )
}

// 正在中断…的提示条（用户点了取消、等后端把当前步骤收尾）。
// 🔴 后端取消是**协作式**的（要等当前那次模型往返返回）⇒ 不给反馈用户以为没点上。
function ComposerStopHint(props) {
  if (!props.stopping) return null
  return (
    <div className="cstop" role="status">
      <span>已请求中断，正在等待当前步骤收尾（最长一次模型往返）…</span>
    </div>
  )
}

// 输入框本体。
function ComposerTextArea(props) {
  const { ctx } = props
  return (
    <textarea
      ref={ctx.ref}
      className="cin"
      value={ctx.value}
      placeholder="描述任务，Enter 发送（Shift+Enter 换行）"
      disabled={ctx.disabled}
      onChange={(e) => ctx.onChange(e.target.value)}
      onKeyDown={(e) => ctx.keyDown(e)}
      onPaste={(e) => ctx.onPaste(e)}
    />
  )
}

// 底行的项目 chip / 下拉。
function ComposerProjectMenuNode(props) {
  const { ctx } = props
  return (
    <ComposerProjectMenu
      projectSelectMode={ctx.projectSelectMode}
      projOptions={ctx.projOptions}
      pickedProjLabel={ctx.pickedProjLabel}
      pendingProjectId={ctx.pendingProjectId}
      projectName={ctx.projectName}
      narrow={ctx.narrow}
      disabled={ctx.disabled}
      open={ctx.projOpen}
      wrapRef={ctx.projWrapRef}
      onToggle={() => ctx.setProjOpen((v) => !v)}
      onPick={(id) => { ctx.setProjOpen(false); if (ctx.onPickProject) ctx.onPickProject(id) }}
      onAdd={() => { ctx.setProjOpen(false); if (ctx.onAddProject) ctx.onAddProject() }}
    />
  )
}

// 底行的模型 chip / 下拉。
function ComposerModelMenuNode(props) {
  const { ctx } = props
  return (
    <ComposerModelMenu
      modelList={ctx.modelList}
      modelId={ctx.modelId}
      pickedLabel={ctx.pickedLabel}
      model={ctx.model}
      narrow={ctx.narrow}
      disabled={ctx.disabled}
      open={ctx.modelsOpen}
      wrapRef={ctx.modelWrapRef}
      onToggle={() => ctx.setModelsOpen((v) => !v)}
      onPick={(id) => { ctx.setModelsOpen(false); if (ctx.onModelChange) ctx.onModelChange(id) }}
      onOpenSettings={() => { ctx.setModelsOpen(false); if (ctx.onOpenModelSettings) ctx.onOpenModelSettings() }}
    />
  )
}
export default function Composer({
  value, onChange, onSend, onStop, busy,
  // 「正在中断…」：用户点了取消、等后端把当前步骤收尾（协作式取消，不会立刻停）。
  stopping = false,
  projectName, model, disabled,
  projectId, onRefRead,
  models, modelId, onModelChange,
  onOpenModelSettings,
  // 草稿会话（未绑定项目）显示「项目」下拉（含「未指定项目」）；
  // 已绑定项目的会话**隐藏选择项**，保持只读 chip（用户原话「已选项目的会话隐藏项目选择项」）。
  projectSelectMode = false,
  projectOptions = null,     // [{ id, name }]；id=0 = 未指定项目（App 传入）
  pendingProjectId = 0,
  onPickProject,
  onAddProject,              // 下拉底行「＋ 新建/打开项目」→ App 走 pick_folder + add_project
  // ---- 附件 / 图片（受控）----
  // 这两组状态**由 App 按会话持有**（草稿要存进 conversationlist.config，且切会话不能串台）。
  // 本轮之前是组件内部 state：切会话时组件不卸载 ⇒ A 会话的附件会跟着出现在 B 会话里。
  attachments = [],
  onAttachmentsChange,
  images = [],
  onImagesChange,
  onPickFiles,               // 原生文件多选（回 [{path,name,size}]）；缺省时退回 <input type=file>
  // ---- 粘贴板 tab（受控）：图片（已上传成文件）/ 文本（原文）----
  pastes = [],
  onPastesChange,
  // ---- 会话级用户消息队列（待发项）----
  // 队列面板挂在 composer 上方；rows 为空 ⇒ 面板不渲染。
  queueRows = [],
  queueEditId = 0,           // 正在编辑的队列项 id（>0 ⇒ 输入框上方显示「发送将覆盖」提示）
  onQueueEdit,               // 编辑：回填输入框
  onQueueInsert,             // 插入：改成插入模式
  onQueueStopInsert,         // 停止&插入：打断当前轮并用这一条跑一轮
  onQueueDelete,             // 删除
  onQueueCancelEdit,         // 放弃编辑（队列项本身不动）
}) {
  const s = useComposerState({ attachments, onAttachmentsChange, images, onImagesChange, onPickFiles, pastes, onPastesChange })
  useComposerEffects(s)
  const d = composerDerived(models, modelId, model, projectOptions, pendingProjectId)
  const ctx = composerCtx(s, d, {
    value, onChange, onSend, onStop, busy, stopping, projectName, disabled, onRefRead,
    modelId, onModelChange, onOpenModelSettings, projectSelectMode, projectOptions,
    pendingProjectId, onPickProject, onAddProject, attachments, images, pastes,
    // 附件 / 图片 / 粘贴 tab 的**写回口**：发送成功后清空要用（漏了 ⇒ ctx.onImagesChange 是 undefined）。
    onAttachmentsChange, onImagesChange, onPickFiles, onPastesChange,
    queueRows, queueEditId, onQueueEdit, onQueueInsert, onQueueStopInsert,
    onQueueDelete, onQueueCancelEdit,
  })
  return <ComposerRoot ctx={ctx} />
}
