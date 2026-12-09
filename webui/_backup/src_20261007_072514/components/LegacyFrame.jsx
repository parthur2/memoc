// 旧页面通过 iframe 嵌入。其自身的 window.cppBridge / window.onCppResult
// 在各自 frame 上下文中工作，结果由 C++ 按发起 frame 回传，互不干扰。
export default function LegacyFrame({ url, title }) {
  return (
    <iframe
      title={title}
      src={url}
      className="w-full h-full border-0 block"
    />
  )
}
