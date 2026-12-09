// selftest-logboxes.mjs —— 日志页「方框区」的纯函数（圈号 / 组内色阶归一 / 方框模型 / hover 提示 / 左栏统计）。
// 锁住：圈号 ①②③；色阶按**组内**归一（子 Agent 互比 / 轮次互比 / 主方框单算）；主会话轮次 = rN、子 Agent 轮次 = srN；标题取正文 > 思考 > 错误。
// 跑法：cd webui && node selftest-logboxes.mjs
import { buildBoxes, circledNo, levelize, boxTitle, roundTitle, boxTip, messageStats, BOX_LEVELS } from './src/lib/logBoxes.js'

let passed = 0
let failed = 0
function check(name, actual, expected) {
  const a = JSON.stringify(actual)
  const e = JSON.stringify(expected)
  if (a === e) { passed++; console.log(`PASS  ${name}`) }
  else { failed++; console.log(`FAIL  ${name}  => 实际 ${a} / 期望 ${e}`) }
}
function checkTrue(name, actual) { check(name, !!actual, true) }

// ---------- 1. 圈号 ----------
check('圈号 1', circledNo(1), '①')
check('圈号 3', circledNo(3), '③')
check('圈号 10', circledNo(10), '⑩')
check('圈号 20', circledNo(20), '⑳')
check('圈号超过 20 用 (n) 兜底', circledNo(21), '(21)')
check('圈号 0 = 空串', circledNo(0), '')

// ---------- 2. 组内归一 ----------
check('归一：最大值 = 最深档', levelize([100, 50, 25]), [5, 3, 2])
check('归一：0 token = 最浅档', levelize([100, 0]), [5, 1])
check('归一：整组都是 0 ⇒ 全 1 档', levelize([0, 0]), [1, 1])
check('归一：空组', levelize([]), [])
check('档数上限 = 5', BOX_LEVELS, 5)

// ---------- 3. 标题 ----------
check('标题：连续空白压成一个', boxTitle('  帮我   写方案 \n 谢谢 '), '帮我 写方案 谢谢')
check('标题：空值', boxTitle(null), '')
check('轮次标题：优先正文', roundTitle({ content: '正文内容', think: '思考', error: '错' }), '正文内容')
check('轮次标题：没正文取思考', roundTitle({ content: '', think: '思考过程', error: '' }), '思考过程')
check('轮次标题：只剩错误', roundTitle({ content: '', think: '', error: '上游 502' }), '上游 502')
check('轮次标题：全空', roundTitle({}), '')

// ---------- 4. 方框模型（用后端回包的形状）----------
const DETAIL = {
  message: {
    msg_id: 77, title: '帮我写一份 XX 方案', summary: '', runstatus: 2,
    usage_tokens: 7000, createtime: 1000, alert: true, alert_count: 1,
  },
  rounds: [
    { round_no: 1, subid: 0, owner: 'main', usage_tokens: 2400, alert: false, alert_count: 0,
      error: '', systemmsg: 'sys', usermsg: 'usr', think: '派子 Agent', content: '已派出', usage: '' },
    { round_no: 2, subid: 0, owner: 'main', usage_tokens: 3100, alert: true, alert_count: 1,
      error: '上游 502', systemmsg: '', usermsg: '', think: '', content: '汇总结果', usage: '' },
  ],
  agents: [
    { subid: 10, seq: 1, msg_id: 77, title: '调研竞品', runstatus: 2, status_text: 'done',
      alert: false, alert_count: 0, usage_tokens: 4200,
      rounds: [{ round_no: 1, subid: 10, owner: 'agent', usage_tokens: 4200, alert: false,
        alert_count: 0, error: '', content: '检索结果', think: '', usage: '', tools: [] }] },
    { subid: 11, seq: 2, msg_id: 77, title: '写方案', runstatus: 3, status_text: 'failed',
      alert: true, alert_count: 2, usage_tokens: 2100,
      rounds: [{ round_no: 1, subid: 11, owner: 'agent', usage_tokens: 2100, alert: true,
        alert_count: 2, error: 'LLM 调用失败', content: '', think: '', usage: '', tools: [] }] },
  ],
}

const boxes = buildBoxes(DETAIL)
check('主方框：kind', boxes.message.kind, 'main')
check('主方框：顶行序号 = 主', boxes.message.no, '主')
check('主方框：token 用消息自己的合计', boxes.message.tokens, 7000)
check('主方框：单算 ⇒ 有 token 就是最深档', boxes.message.level, 5)
check('主方框：告警标记透传', boxes.message.alert, true)
check('主方框：告警条数透传', boxes.message.alertCount, 1)

check('子 Agent 方框数', boxes.agents.length, 2)
check('子 Agent 方框 1 的序号', boxes.agents[0].no, '①')
check('子 Agent 方框 2 的序号', boxes.agents[1].no, '②')
check('子 Agent 方框 1 的 token', boxes.agents[0].tokens, 4200)
check('子 Agent 组内归一：大的最深、小的浅', [boxes.agents[0].level, boxes.agents[1].level], [5, 3])
check('子 Agent 方框带自己的轮次', boxes.agents[0].rounds.length, 1)
check('子 Agent 的轮次用 sr 前缀', boxes.agents[0].rounds[0].no, 'sr1')

check('主会话轮次用 r 前缀', boxes.rounds.map((r) => r.no), ['r1', 'r2'])
check('轮次组内归一（主会话轮 + 子 Agent 轮一起比）',
  boxes.rounds.map((r) => r.level), [3, 4])
check('轮次组内归一：子 Agent 那轮最深',
  boxes.agents[0].rounds[0].level, 5)
check('轮次带 alert', boxes.rounds[1].alert, true)

// 空回包不许炸
const empty = buildBoxes(null)
check('空回包：主方框有 key', !!empty.message.key, true)
check('空回包：没有子 Agent', empty.agents.length, 0)
check('空回包：没有轮次', empty.rounds.length, 0)

// ---------- 4b. hover 提示（15px 方块里放不下 ⇒ 标题/token/告警条数全进提示）----------
check('提示：主方框（序号 · 标题 · token · 告警条数）', boxTip(boxes.message),
  '主 · 帮我写一份 XX 方案 · 6.8K token · 告警 1 条')
check('提示：子 Agent（无告警则不带告警段）', boxTip(boxes.agents[0]),
  '① · 调研竞品 · 4.1K token')
check('提示：子 Agent 带告警条数', boxTip(boxes.agents[1]),
  '② · 写方案 · 2.1K token · 告警 2 条')
check('提示：轮次用轮号前缀', boxTip(boxes.rounds[0]), 'r1 · 已派出 · 2.3K token')
check('提示：没有标题就只剩序号与 token', boxTip({ no: 'r9', title: '', tokens: 100 }),
  'r9 · 100 token')
check('提示：空方框', boxTip(null), '')

// ---------- 5. 左栏统计 ----------
const MSG = {
  rounds: [
    { subs: [{ alert: true }], tools: [{ ok: false }, { ok: true }],
      details: [{ type: 'error', len: 12 }] },
    { subs: [], tools: [], details: [] },
  ],
}
check('左栏统计：轮数', messageStats(MSG).rounds, 2)
check('左栏统计：子 Agent 数', messageStats(MSG).agents, 1)
check('左栏统计：告警数（失败工具 + 报错轮 + 告警子 Agent）', messageStats(MSG).alerts, 3)
check('左栏统计：空消息', messageStats(null).rounds, 0)

// ---------- 6. 失败成本 + 主/子拆分（2026-10-30 P1-2）----------
const DETAIL2 = {
  message: {
    msg_id: 78, title: '跑崩了', summary: '', runstatus: 2,
    usage_tokens: 9000, usage_main: 3000, usage_sub: 6000, failed_tokens: 2100,
    createtime: 1000, alert: true, alert_count: 1,
  },
  rounds: [
    { round_no: 1, subid: 0, owner: 'main', usage_tokens: 3000, alert: false, alert_count: 0,
      error: '', systemmsg: '', usermsg: '', think: '', content: '', usage: '', tools: [] },
  ],
  agents: [
    { subid: 12, seq: 1, msg_id: 78, title: '跑崩的子 Agent', runstatus: 3, status_text: 'failed',
      alert: true, alert_count: 1, usage_tokens: 2100,
      cost: { usage_tokens: 2100, performtk: 42.5, duration_ms: 8123, rounds: 5, failed_rounds: 2 },
      rounds: [] },
  ],
}
const boxes2 = buildBoxes(DETAIL2)
check('主方框：主会话 token 拆分', boxes2.message.mainTokens, 3000)
check('主方框：子 Agent token 拆分', boxes2.message.subTokens, 6000)
check('主方框：token 仍是消息总数', boxes2.message.tokens, 9000)
check('提示：主方框给出主/子拆分', boxTip(boxes2.message),
  '主 · 跑崩了 · 8.8K token · 主 2.9K + 子 5.9K · 告警 1 条')
check('提示：子 Agent 给出失败成本（烧了多少才失败）', boxTip(boxes2.agents[0]),
  '① · 跑崩的子 Agent · 2.1K token · 告警 1 条 · 失败烧掉 2.1K token · 8 秒 · 2 轮失败')
check('左栏统计：失败烧掉的 token', messageStats({ ...MSG, failedTokens: 2100 }).failedTokens, 2100)
check('左栏统计：没有失败成本就是 0', messageStats(MSG).failedTokens, 0)

console.log('')
console.log(`==== selftest-logboxes: ${passed} PASS / ${passed + failed} TOTAL ====`)
if (failed) {
  console.log(`失败 ${failed} 项`)
  process.exit(1)
}
console.log('ALL PASS')
