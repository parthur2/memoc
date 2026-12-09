import { defineConfig } from 'vite'
import react from '@vitejs/plugin-react'

import { resolve } from 'path'

// 说明：
// - base:'./' 让资源引用相对路径，配合 file:// 加载（CEF 桌面壳）。
// - 🔴 产物是**外链** `assets/index-*.js` + `assets/index-*.css`，**不是**内联单文件。
//   载得进来靠的是 CEF 侧无条件开的 `--allow-file-access-from-files`
//   （src/window/webview_window.cpp）。⚠ 若哪天去掉那个开关，页面会整体白屏 ——
//   届时要恢复 `vite-plugin-singlefile`（依赖已在 devDependencies），而不是只删开关。
// - 单页 React 应用：入口 index.html，dev 时根路径直接预览。
export default defineConfig({
  base: './',
  // 🔴 必须有 plugins:[react()]，否则 esbuild 退到 classic JSX 变换：
  //    产物里出现裸的 `React.createElement(...)`（实测 128 处）而没有任何
  //    `React` 绑定 → 页面一加载就 `Uncaught ReferenceError: React is not defined`。
  //    只有 main.jsx 一个文件 import 了 React，其余 .jsx 都没有。
  plugins: [react()],

  build: {
    outDir: 'dist',
    emptyOutDir: true,
    rollupOptions: {
      input: resolve(__dirname, 'index.html')
    }
  }
})
