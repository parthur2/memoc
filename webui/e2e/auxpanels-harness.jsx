// auxpanels-harness.jsx —— 右侧辅助面板（工具调用 / 警告·错误）+ 对话区工具卡的**真 DOM** 挂载页
// 本页挂**真组件**（Conv / ToolCard / ToolFeed / AlertLog），不复制渲染逻辑 ——
// 复制了就测不到真实链路（与「直调桥命令绕过 React」是同一类坑）。
import React from 'react'
import { createRoot } from 'react-dom/client'
import Conv from '../src/components/zone/col/Conv'
import ToolCard from '../src/components/zone/col/ToolCard'
import ToolFeed from '../src/components/zone/aside/ToolFeed'
import AlertLog from '../src/components/zone/aside/AlertLog'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

// 模型用 JSON 形态吐工具调用（minimax 系）—— 用户截图里的那串。
const JSON_CALL_MSG = '我来执行一下。\n{"name": "shell", "arguments": {"command": "dir"}}'

createRoot(document.getElementById('root')).render(
  <div>
    {/* ① 对话区：JSON 形态的工具调用不该平铺进气泡 */}
    <div className="case" data-case="conv-json">
      <Conv
        messages={[
          { id: 'm1', role: 'user', content: '跑个 dir', time: '10:00:00' },
          { id: 'm2', role: 'assistant', content: JSON_CALL_MSG, time: '10:00:01' },
        ]}
        feed={[]}
        busy={false}
        agentName="main"
        round={1}
      />
    </div>

    {/* ② 工具卡：失败原因（output 为空、只有 err）必须显示出来 */}
    <div className="case" data-case="toolcard-err">
      <ToolCard
        row={{
          key: 't1-1-file_edit', group: '写入', name: 'file_edit', icon: 'err',
          ok: false, running: false, round: 1, step: 1,
          delta: '', plus: '', minus: '',
          summary: '编辑 a.txt', target: 'a.txt', ms: '12 ms',
          out: '', err: 'old_string not found', params: ['{"path":"a.txt"}'],
        }}
      />
    </div>

    {/* ③ 右侧「工具调用」：按 round 分组、轮号升序、复用 ToolCard */}
    <div className="case" data-case="toolfeed">
      <ToolFeed
        count={3}
        diffs={null}
        feed={[
          { key: 't2-1-shell', group: '执行', name: 'shell', icon: 'ok', ok: true, running: false,
            round: 2, step: 1, delta: '', plus: '', minus: '', summary: '跑 dir', target: 'dir',
            ms: '30 ms', out: 'a.txt', err: '', params: [] },
          { key: 't1-1-file_read', group: '读取 / 检索', name: 'file_read', icon: 'ok', ok: true,
            running: false, round: 1, step: 1, delta: '', plus: '', minus: '',
            summary: '读 a.txt', target: 'a.txt', ms: '5 ms', out: '内容', err: '', params: [] },
          { key: 't1-2-file_edit', group: '写入', name: 'file_edit', icon: 'err', ok: false,
            running: false, round: 1, step: 2, delta: '', plus: '', minus: '',
            summary: '编辑 a.txt', target: 'a.txt', ms: '8 ms', out: '',
            err: 'old_string not found', params: [] },
        ]}
      />
    </div>

    {/* ④ 右侧「警告/错误」：每行有标题、点击展开看内容 */}
    <div className="case" data-case="alertlog">
      <AlertLog
        count={2}
        logDir="D:/logs"
        alerts={[
          { key: 'ha1', level: 'err', at: '10:00:03', at_ms: 1, round: 1,
            title: 'file_edit 失败', text: 'old_string not found' },
          { key: 'ha2', level: 'warn', at: '10:00:05', at_ms: 2, round: 2,
            title: '[工具失败] shell：命令超时', text: '[工具失败] shell：命令超时' },
        ]}
      />
    </div>
  </div>,
)

//
// 起因（用户 2026-10-22 一批需求）：
//   ② 内置工具失败信息要在 UI 显示出来（还要求传给 LLM —— 后端已完成）
//   ③ 原始 tool call JSON 泄到正文里
//   ④ 右侧「警告/错误」页签要从数据库取、排序、每行有标题、点击展开
//   ⑥ 右侧「工具调用」按 round 顺序显示、复用对话区工具卡（可展开/收缩）
//
