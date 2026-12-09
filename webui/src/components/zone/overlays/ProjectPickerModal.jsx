// ProjectPickerModal.jsx — 项目选择器弹层（Overlay）
// 数据：projects[]（lib/projects.js 的 project 行）：display_name / path / session_count / project_id；交互 = 点项目行 → onPick。
// 新增项目 = 两步：①「新增项目」按钮 → pick_folder 弹**原生目录对话框**（C++ IFileDialog）；② 选中后取**目录名**预填「项目名称」（可改），确认 → onAdd({ path, displayName, alsoCreate })；用户取消 ⇒ 静默收场不报错。
import { useEffect, useRef, useState } from 'react'
import Modal from './Modal'
import { Icon } from '../shared/icons'
import { pickFolder } from '../../../lib/projects/commands'

// 目录路径 → 默认项目名：剥掉尾部斜杠后取最后一段；根目录（"D:\" 这类无末段的）退化为路径本身。
function dirNameOf(p) {
  const trimmed = (p || '').replace(/[\\/]+$/, '')
  const seg = trimmed.split(/[\\/]/).pop()
  return seg || trimmed
}

// 弹层的本地状态：新增项目开关 / 原生对话框开关 / 已选目录 / 目录错误 / 名称输入焦点。
function useProjectPickerState(open, handlers) {
  const { onPick, onAdd, busy } = handlers
  const [alsoCreate, setAlsoCreate] = useState(true)
  // 原生对话框开着（期间本层按钮全禁用）
  const [picking, setPicking] = useState(false)
  // { path, name } —— 名称确认面板
  const [picked, setPicked] = useState(null)
  const [pickErr, setPickErr] = useState('')
  const nameRef = useRef(null)

  useEffect(() => {
    if (open) { setAlsoCreate(true); setPicked(null); setPickErr(''); setPicking(false) }
  }, [open])

  // 名称确认面板出现 → 焦点进名称输入并全选（默认即目录名，改起来最快）
  useEffect(() => {
    if (picked && nameRef.current) { nameRef.current.focus(); nameRef.current.select() }
  }, [picked])

  function pick(p) { onPick && onPick(p, { alsoCreate }) }

  async function startAdd() {
    setPickErr('')
    setPicking(true)
    try {
      const r = await pickFolder({ title: '选择项目目录' })
      if (r && r.path) setPicked({ path: r.path, name: dirNameOf(r.path) })
    } catch (e) {
      setPickErr(String((e && e.message) || e))
    } finally {
      setPicking(false)
    }
  }

  function confirmAdd() {
    if (!picked || !picked.name.trim() || busy) return
    onAdd && onAdd({ path: picked.path, displayName: picked.name.trim(), alsoCreate })
    setPicked(null)
  }

  return {
    alsoCreate, setAlsoCreate, picking, picked, setPicked, pickErr, nameRef,
    pick, startAdd, confirmAdd,
  }
}

// 项目列表（点一行 = 选中该项目）。
function ProjectPickList(props) {
  const { projects, busy, onPick } = props
  return (
    <div className="z-pick-list" role="listbox" aria-label="项目列表">
      {projects.length === 0 && (
        <div className="z-empty-hint">还没有项目 —— 点右下角「新增项目」从磁盘选一个目录。</div>
      )}
      {projects.map((p) => (
        <button
          key={p.project_id}
          className="z-pick-row"
          role="option"
          aria-selected="false"
          onClick={() => onPick(p)}
          disabled={busy}
        >
          <Icon name="folder" size={15} className="z-pick-ic" />
          <span className="z-pick-tx">
            <b>{p.display_name}</b>
            <span className="z-pick-path">{p.path}</span>
          </span>
          <span className="z-pick-n">{p.session_count ?? 0} 会话</span>
        </button>
      ))}
    </div>
  )
}

// 「同时在该项目下建一个新会话」勾选项。
function CreateSessionCheck(props) {
  const { checked, onChange } = props
  return (
    <label className="z-check">
      <input type="checkbox" checked={checked} onChange={onChange} />
      同时在该项目下建一个新会话
    </label>
  )
}

// 新增项目表单：目录路径（只读）+ 项目名称（默认取目录名，可修改）。
function AddProjectForm(props) {
  const { picked, setPicked, nameRef, busy, picking, onConfirm } = props
  return (
    <div className="z-addform">
      <div className="z-addform-h">新增项目</div>
      <div className="z-field">
        <label>目录路径</label>
        <input readOnly value={picked.path} aria-label="项目目录路径（已选择）" />
      </div>
      <div className="z-field">
        <label>项目名称（默认取目录名，可修改）</label>
        <input
          ref={nameRef}
          value={picked.name}
          onChange={(e) => setPicked({ ...picked, name: e.target.value })}
          aria-label="项目名称"
        />
      </div>
      <div className="z-addform-actions">
        <button className="z-btn" onClick={() => setPicked(null)} disabled={busy || picking}>重选目录</button>
        <button className="z-btn primary" onClick={onConfirm} disabled={!picked.name.trim() || busy}>
          确认添加
        </button>
      </div>
    </div>
  )
}

// 弹层底部按钮：取消 / 新增项目（拉起原生目录对话框）。
function PickerFooter(props) {
  const { busy, picking, onClose, onStartAdd } = props
  return (
    <>
      <button className="z-btn" onClick={onClose} disabled={busy}>取消</button>
      <button className="z-btn primary" onClick={onStartAdd} disabled={busy || picking}>
        <Icon name="plus" size={13} />新增项目
      </button>
    </>
  )
}

export default function ProjectPickerModal({
  open,
  projects = [],
  onPick,
  onAdd,
  onClose,
  allowCreateSession = true,
  busy = false,
}) {
  const st = useProjectPickerState(open, { onPick, onAdd, busy })
  const { alsoCreate, setAlsoCreate, picking, picked, setPicked, nameRef } = st
  const { pickErr, pick, startAdd, confirmAdd } = st

  return (
    <Modal
      open={open}
      title="选择项目"
      subtitle="选中后可在该项目下开一个新会话"
      onClose={onClose}
      width={520}
      footer={<PickerFooter busy={busy} picking={picking} onClose={onClose} onStartAdd={startAdd} />}
    >
      <ProjectPickList projects={projects} busy={busy} onPick={pick} />

      {allowCreateSession && (
        <CreateSessionCheck checked={alsoCreate} onChange={(e) => setAlsoCreate(e.target.checked)} />
      )}

      {pickErr && <div className="z-rail-err" role="alert">选择目录失败：{pickErr}</div>}

      {picked && (
        <AddProjectForm
          picked={picked}
          setPicked={setPicked}
          nameRef={nameRef}
          busy={busy}
          picking={picking}
          onConfirm={confirmAdd}
        />
      )}
    </Modal>
  )
}
