// railaux-harness.jsx —— Z7 最右图标轨道（IconTrack）+ 辅助区默认页签（AuxPane）的**真 DOM** 挂载页
// 本页挂**真组件**（IconTrack / AuxPane），不复制渲染逻辑 —— 复制了就测不到真实链路。
// 样式作用域是 .z-shell（shell_c 段的 .rail/.rb 都包在 .z-shell 里）⇒ 外层必须挂 .z-shell。
import React, { useState } from 'react'
import { createRoot } from 'react-dom/client'
import IconTrack from '../src/components/zone/shell/IconTrack'
import AuxPane from '../src/components/zone/aside/AuxPane'
import WebBrowser from '../src/components/zone/aside/WebBrowser'
import FileView from '../src/components/zone/aside/FileView'
import Markdown from '../src/components/zone/shared/Markdown'
import { MdLinkCtx } from '../src/components/zone/shared/MdLinkCtx'
import { AUX_DEFAULT_TOOL, AUX_DEFAULT_OPEN, toggleAuxTab } from '../src/lib/auxTools'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 一份**真实形态**的 tasksteps 原文（LLM 自报的 <section tp=tasksteps>）⇒ 步骤面板有内容可渲染。
// 🔴 属性值**不带引号**（后端 cleanAttrValue 的协议形态，见 agent/infra/llm/section_protocol.h）：
//    带引号写出来前端 parseAttrs 不会剥引号 ⇒ tp 变成 "tasksteps"（带引号）⇒ 匹配不上 ⇒ 步骤解析为 0 条。
const TASKSTEPS = '<section tp=tasksteps>'
  + '<step index=1 title=读需求 description=读用户描述 status=done></step>'
  + '<step index=2 title=改代码 description=按需求改代码 status=running></step>'
  + '</section>'

// IconTrack：真组件 + 真状态（点「警告 / 错误」要能进 on 态，否则测不到左侧高亮条）。
// 🔴 2026-11-01：轨道的「警告 / 错误」现在是**辅助区页签启动器** ⇒ on 态 = 该 aux 页签正开着；
//    启动器是**开关**语义（没开就开、已开就关）⇒ 这里复用 App.jsx 的同一套纯函数。
function RailCase() {
  const [auxTabs, setAuxTabs] = useState(AUX_DEFAULT_OPEN)
  const [auxTool, setAuxTool] = useState(AUX_DEFAULT_TOOL)
  const onOpenAuxTab = (t) => {
    const next = toggleAuxTab(auxTabs, auxTool, t)
    setAuxTabs(next.tabs)
    setAuxTool(next.active)
  }
  return (
    <div className="case" data-case="rail">
      <IconTrack
        counts={{ alerts: 0 }}
        auxTabs={auxTabs}
        onOpenAuxTab={onOpenAuxTab}
      />
    </div>
  )
}

// 内置浏览器页签：真组件 + 真状态（网址 tab 能新建 / 能关 / 右键能出批量关闭菜单）。
function WebCase() {
  const [webTabs, setWebTabs] = useState([])
  const [webActive, setWebActive] = useState(0)
  return (
    <div className="case" data-case="web">
      <WebBrowser
        projectPath="C:/proj"
        webTabs={webTabs}
        setWebTabs={setWebTabs}
        webActive={webActive}
        setWebActive={setWebActive}
      />
    </div>
  )
}

// 「文件查看」页签：真组件 + 真状态（子 tab 工具行 + 每颗的关闭钮）。
function FileCase() {
  const [fileTabs, setFileTabs] = useState([
    { id: 1, path: 'C:/proj/doc/a.md', name: 'a.md' },
    { id: 2, path: 'C:/proj/doc/b.md', name: 'b.md' },
  ])
  const [fileActive, setFileActive] = useState(2)
  return (
    <div className="case" data-case="fileview">
      <FileView
        fileTabs={fileTabs}
        setFileTabs={setFileTabs}
        fileActive={fileActive}
        setFileActive={setFileActive}
      />
    </div>
  )
}

// markdown 链接：真渲染 + 真上下文（动作记在 .md-calls 上供 e2e 断言）。
const MD_DOC = '[网址](https://example.com/x) [文件](./b.md) [网页](./page.html)'
function MdCase() {
  const [calls, setCalls] = useState([])
  const actions = {
    openBuiltin: (u) => setCalls((c) => [...c, { act: 'builtin', u }]),
    openExternal: (u) => setCalls((c) => [...c, { act: 'external', u }]),
    openFile: (p) => setCalls((c) => [...c, { act: 'file', p }]),
  }
  return (
    <div className="case" data-case="mdlinks">
      <MdLinkCtx.Provider value={{ actions, projectRoot: 'C:/proj' }}>
        <Markdown text={MD_DOC} basePath="C:/proj/doc/a.md" />
      </MdLinkCtx.Provider>
      <span className="md-calls" data-calls={JSON.stringify(calls)} />
    </div>
  )
}

createRoot(document.getElementById('root')).render(  <div className="z-shell" data-theme="dark" data-layout="wide">
    <div className="z-body">
      <div className="main">
        <div className="col" />
      </div>

      {/* ① Z7 最右图标轨道 */}
      <RailCase />

      {/* ② 辅助区：按**默认页签常量**渲染（真源 = lib/auxTools.js 的 AUX_DEFAULT_TOOL）*/}
      <div className="case" data-case="aux">
        <AuxPane
          tool={AUX_DEFAULT_TOOL}
          tabs={AUX_DEFAULT_OPEN}
          onToolChange={() => {}}
          onTabClose={() => {}}
          width={560}
          onWidthChange={() => {}}
          feed={[]}
          alerts={[]}
          tasksteps={TASKSTEPS}
          agentName="main"
          projectId=""
          projectPath=""
        />
      </div>

      {/* ③ 辅助区「内置浏览器」页签（真组件；网址页签条 + 地址栏 + 工具条 + 空态）*/}
      <WebCase />

      {/* ④ 辅助区「文件查看」页签（真组件；子 tab 工具行 + 内容区）*/}
      <FileCase />

      {/* ⑤ markdown 链接（真渲染 + 真上下文；左键动作与右键菜单）*/}
      <MdCase />
    </div>
  </div>,
)

//
// 起因（用户 2026-10-22 第二轮）：
//   ① 最右侧 rail 区宽度改成 45px，里面的工具按钮左右居中；
//   ② aux-bar 的工具默认显示「任务步骤」。
//
