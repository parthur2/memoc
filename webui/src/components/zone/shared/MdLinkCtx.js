// MdLinkCtx.js —— markdown 链接的**动作上下文**（React Context）。
// 壳体层注入 actions（开内置浏览器 / 开默认浏览器 / 开文件查看）+ projectRoot；Markdown 再补上本文档的 basePath。
import { createContext, useContext } from 'react'

// 没有 Provider 时的默认值：actions 为空 ⇒ 链接退回浏览器原生行为。
export const MdLinkCtx = createContext({ actions: null, projectRoot: '', basePath: '' })

// 取当前上下文。
export function useMdLinkCtx() {
  return useContext(MdLinkCtx)
}
