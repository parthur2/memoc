// logsub-harness.jsx —— Z2「日志」页**子 Agent 区块**的真 DOM 挂载页。
// 挂**真组件** LogTree + 真归一函数（normalizeTree / subAgentNodes / attachSubAgents），
// 数据是后端回包的形状（load_session_tree + load_session_subagents）⇒ 渲染链路与线上一致。
import React from 'react'
import { createRoot } from 'react-dom/client'
import LogTree from '../src/components/zone/pages/LogTree'
import { normalizeTree, filterTree } from '../src/lib/logTree'
import { subAgentNodes, attachSubAgents } from '../src/lib/subAgentLog'
import '../src/styles/zone.scss'
import '../src/styles/zone-bands.scss'

const USAGE = '{"actual":{"context":6979,"input":6901,"output":78},"limits":{"context":262144}}'

// load_session_tree 的回包（消息 → 轮次 → 工具 + 运行事件）。
const TREE_RAW = {
  messages: [{
    id: 77, model_id: 'mimo-v2.6-flash', message: '给我画下前端的流程图和结构图。',
    summary: '', tasksteps: '', result_summary: '', result: '', file_changes: '[]',
    createtime: 0, lastupdate: 0, runstatus: 2, usage_tokens: 30000, performtk: 40,
  }],
  rounds: [
    { message_id: 77, round_id: 2, sub_id: 0, rtype: 0, ts_ms: 0, model_id: 'mimo-v2.6-flash',
      systemmsg: '你是调度 Agent', usermsg: '用户输入', compressed_ctx: '', error: '',
      think: '先派个子 Agent', content: '', toolcalls: '', section: '',
      usage: USAGE, usage_tokens: 7630, performtk: 75.4 },
    { message_id: 77, round_id: 3, sub_id: 0, rtype: 0, ts_ms: 0, model_id: 'mimo-v2.6-flash',
      systemmsg: '你是调度 Agent', usermsg: '用户输入', compressed_ctx: '', error: '',
      think: '并行派三个', content: '', toolcalls: '', section: '',
      usage: USAGE, usage_tokens: 8299, performtk: 20.1 },
  ],
  tools: [
    { message_id: 77, round_id: 2, ts_ms: 0, durations_ms: 153651, tool_name: 'agent_invoke',
      input: '{"title":"分析前端结构"}', output: '{"ok":true,"subid":9}', errormsg: '',
      status: 'done', is_scheduler: true },
    { message_id: 77, round_id: 3, ts_ms: 0, durations_ms: 500, tool_name: 'agent_spawn',
      input: '{"tasks":[{"title":"绘制目录结构图"}]}', output: '{"ok":true,"subids":[10,11]}',
      errormsg: '', status: 'done', is_scheduler: true },
    { message_id: 77, round_id: 3, ts_ms: 0, durations_ms: 30, tool_name: 'shell',
      input: '{"cmd":"dir"}', output: '', errormsg: '命令失败', status: 'error', is_scheduler: false },
  ],
  events: [],
  context_window: 262144,
}

// load_session_subagents 的回包（每个子 Agent 自带「谁派生了它」）。
const AGENTS = [
  {
    subid: 9, title: '分析前端结构并制定绘图步骤', runstatus: 2, status_text: 'done', errormsg: '',
    message: '你是一个需求分析子 Agent', result_summary: '已完成前端结构分析', file_changes: '[]',
    createtime: 1000, lastupdate: 9000, duration_ms: 8000, alert: false,
    parent_toolcall_id: 1729, parent_tool_name: 'agent_invoke', parent_message_id: 77, parent_round: 2,
    rounds: [{
      round_no: 1, think: '先看看 src 目录', content: '前端是 Vite + React', error: '',
      usage: USAGE, usage_tokens: 6979, performtk: 45.6, usermsg: '子 Agent 的输入', systemmsg: '子 Agent 的系统提示',
      tools: [{ toolcall_id: 1801, tool_name: 'file_read', round_no: 1, target: 'package.json',
        input: '{"path":"package.json"}', output: '{"name":"memoc"}', status: 'done', errormsg: '', durations_ms: 12 }],
    }],
  },
  {
    subid: 10, title: '绘制目录结构图与组件层级图', runstatus: 3, status_text: 'failed',
    errormsg: 'LLM 调用失败：服务端返回错误', message: '你是一个绘图子 Agent', result_summary: '', file_changes: '',
    createtime: 2000, lastupdate: 3000, duration_ms: 1000, alert: true,
    parent_toolcall_id: 1750, parent_tool_name: 'agent_spawn', parent_message_id: 77, parent_round: 3,
    rounds: [{
      round_no: 1, think: '', content: '', error: 'LLM 调用失败', usage: USAGE, usage_tokens: 0,
      performtk: 0, usermsg: '', systemmsg: '', tools: [],
    }],
  },
  {
    subid: 14, title: '绘制视图切换图（被并发上限拒绝）', runstatus: 3, status_text: 'failed',
    errormsg: '已达并发上限(4)', message: '任务书', result_summary: '', file_changes: '',
    createtime: 2500, lastupdate: 2500, duration_ms: 0, alert: true,
    parent_toolcall_id: 0, parent_tool_name: '', parent_message_id: 0, parent_round: 0, rounds: [],
  },
]

const base = normalizeTree(TREE_RAW)
const tree = attachSubAgents(base, subAgentNodes(AGENTS, base.limit, base.modelLimit))

function Harness() {
  return (
    <div className="z-shell" data-theme="dark" data-layout="studio">
      <div className="z-body">
        <div className="main">
          <div className="col">
            <div id="all"><LogTree tree={tree} expanded={new Set()} onExpand={() => {}} /></div>
            <div id="alert" style={{ display: 'none' }}>
              <LogTree tree={filterTree(tree, 'alert')} expanded={new Set()} onExpand={() => {}} />
            </div>
            <div id="subonly" style={{ display: 'none' }}>
              <LogTree tree={filterTree(tree, 'sub')} expanded={new Set()} onExpand={() => {}} />
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

createRoot(document.getElementById('root')).render(<Harness />)
