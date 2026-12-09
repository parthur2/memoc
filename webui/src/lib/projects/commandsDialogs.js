// projects/commandsDialogs.js —— 原生对话框命令（pick_files / pick_folder / pick_images）。
// 🔴 同样**不走 callOrMock**：dev 预览（无壳）没有原生通道 ⇒ 如实抛错，不编造路径。
// 超时按「原生模态对话框」给（见 NATIVE_DIALOG_TIMEOUT_MS 的注释）。

import { bridgeAvailable, callGlobalBridge, NATIVE_DIALOG_TIMEOUT_MS } from '../bridge'
import { throwIfFailed } from './commandsBase'

// 后端命令名: pick_files { title? }（哨兵同上）
// —— 原生文件多选对话框，回 { paths: [绝对路径] }；用户取消 → paths: []（不是错误）。
// 与 pick_folder / pick_images 同一模式：dev 预览无壳 ⇒ 如实抛错，不编假路径。
export async function pickFiles({ title } = {}) {
  if (!bridgeAvailable()) throw new Error('dev 预览无原生文件对话框（需在 memoc 桌面壳内使用）')
  const res = await callGlobalBridge('pick_files', { title }, NATIVE_DIALOG_TIMEOUT_MS)
  return throwIfFailed(res, 'pick_files')
}

// 后端命令名: pick_folder { title?, initial_dir? }（哨兵同上）
// 🔴 不走 callOrMock：dev 预览（无壳）没有原生对话框通道，**如实抛错**（与 read_text_file 同纪律），
//    而不是假装"选好了"返回一个编造路径 —— 假路径会被当真去 add_project。
export async function pickFolder({ title, initialDir } = {}) {
  // —— 2026-10-14：弹**原生目录选择对话框**（C++ IFileDialog，FOS_PICKFOLDERS），项目选择器
  //    「新增项目」的选目录入口（替代旧的手输路径表单）。
  // 返回 { path }；用户取消 → { path: "" }（**取消不是错误**，调用方静默收场，不 Toast）。
  if (!bridgeAvailable()) {
    throw new Error('dev 预览无原生对话框通道（目录选择需在 memoc 桌面壳内使用）')
  }
  // 超时必须按「原生模态对话框」给（见 NATIVE_DIALOG_TIMEOUT_MS 的注释）—— 默认 8s 会把
  // 用户正常翻目录判成失败，选中的路径直接丢。
  const res = await callGlobalBridge('pick_folder',
    { title: title || '', initial_dir: initialDir || '' }, NATIVE_DIALOG_TIMEOUT_MS)
  return throwIfFailed(res, 'pick_folder')
}

// 后端命令名: pick_images { title? }（哨兵同上）
// 返回 { paths: [...] }（绝对路径数组）；用户取消 → { paths: [] }（**取消不是错误**，与 pickFolder 同口径）。
// 🔴 不走 callOrMock：dev 预览（无壳）没有原生对话框通道，**如实抛错**（与 pickFolder 同纪律）。
export async function pickImages({ title } = {}) {
  // —— 弹**原生图片选择对话框**（C++ IFileDialog 多选 + 图片扩展名过滤），桌面端
  //    vision 图片入口。为什么要原生对话框：CEF 的 File 对象没有 .path（见 Composer 头注释），
  //    而 vision 链路要的是**真实绝对路径**（后端按路径读文件 → base64 data URL 进请求体），
  //    原生对话框是唯一能拿到真路径的通道。
  if (!bridgeAvailable()) {
    throw new Error('dev 预览无原生对话框通道（图片选择需在 memoc 桌面壳内使用）')
  }
  const res = await callGlobalBridge('pick_images', { title: title || '' }, NATIVE_DIALOG_TIMEOUT_MS)
  return throwIfFailed(res, 'pick_images')
}
