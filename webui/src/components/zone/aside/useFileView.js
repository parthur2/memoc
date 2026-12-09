// useFileView.js —— aux「文件查看」的数据 hook：读当前子 tab 的文件内容。
// markdown 走渲染、文本走等宽预览、图片走 file:/// 直出；二进制如实说「不支持预览」。
import { useCallback, useEffect, useState } from 'react'
import { readTextFile } from '../../../lib/projects'
import { previewKind } from '../../../lib/pbFiles'

// 参数：activeTab = 当前子 tab（{id,path,name}，可空）。返回：{ text, meta, error, loading, kind, reload }。
export function useFileView(activeTab) {
  const [text, setText] = useState('')
  const [meta, setMeta] = useState({ bytes: 0, truncated: false })
  const [error, setError] = useState('')
  const [loading, setLoading] = useState(false)

  const path = activeTab ? activeTab.path : ''
  const kind = previewKind(activeTab ? activeTab.name : '')

  const load = useCallback(async (p, k) => {
    if (!p) return
    if (k === 'image') {
      setText('')
      setMeta({ bytes: 0, truncated: false })
      setError('')
      return
    }
    setLoading(true)
    try {
      const res = await readTextFile({ projectId: 0, path: p })
      setText(res.text || '')
      setMeta({ bytes: res.bytes || 0, truncated: !!res.truncated })
      setError('')
    } catch (e) {
      setText('')
      setError(e?.message || String(e))
    } finally {
      setLoading(false)
    }
  }, [])

  useEffect(() => { load(path, kind) }, [path, kind, load])

  return { text, meta, error, loading, kind, reload: useCallback(() => load(path, kind), [path, kind, load]) }
}
