// uipc_emit.h —— midware 端 uipc 事件 emit 工具层(不依赖 CEF)
// 旧 agent/uipc/ui_event_encode.h 已经是真源,本头只是 midware 风格的薄包装
// (后续 midware 想替换 uipc 协议时改这里即可)。
#pragma once
#include <string>
#include <vector>
#include <functional>
#include <utility>

#include "../../uipc/ui_event_wire.h"   // DiffHunkWire（事件线格式结构，header-only 零依赖）

namespace midware {

// 给 CefFrame 投递 + WS 事件通道的统一封装(不直接 include CEF,
// 通过 std::function 注入,调用方在 chat_assemble_run.cpp 里绑定)。
using FrameEmitFn = std::function<void(const std::string& sid, const std::string& ev_json)>;
// ev_json 是已 stripEOL 的紧凑 JSON + '\n' 的事件串;js 是 "window.onCppEvent(...)" JS 串

// 由 chat_assemble_run.cpp 在每次 RunAgentSessionAndPostDone 开头绑定(捕获 frame)。
// 进程级单槽:只给「没有会话归属」的兜底路径用(单跑/自检)。
void SetFrameEmitter(FrameEmitFn fn);

// per-sid 发射器:每个在跑的会话占一个槽位,事件按 sid 路由到自己的 frame。
// 🔴 为什么必须有(2026-10-24 用户报障「切换会话后无法恢复流式显示 + chat_start 600s 超时」):
//   原来只有一个全局槽,后启动的 run 会抢走它、先结束的 run 收尾时又把它清成空
//   ⇒ 另一个在跑的会话后续事件(含 finish)全部丢失 ⇒ 前端永远等不到 finish。
void SetFrameEmitterFor(const std::string& sid, FrameEmitFn fn);
void ClearFrameEmitterFor(const std::string& sid);

// 帧发射器守卫：析构时解绑本 sid 的发射器槽位（已显式解绑则放行）。
// 🔴 为什么必须 RAII：绑定在 run 开头、解绑在收尾，两者之间任何异常/早退都会留下
//    **指向已销毁 frame 的悬垂槽位** ⇒ 该 sid 后续事件全部投递到野指针。
class ScopedFrameEmitter {
public:
    explicit ScopedFrameEmitter(std::string sid) : sid_(std::move(sid)) {}
    ScopedFrameEmitter(ScopedFrameEmitter&& other) noexcept
        : sid_(std::move(other.sid_)), active_(other.active_) {
        other.active_ = false;
    }
    ScopedFrameEmitter(const ScopedFrameEmitter&) = delete;
    ScopedFrameEmitter& operator=(const ScopedFrameEmitter&) = delete;
    ~ScopedFrameEmitter() {
        if (active_) ClearFrameEmitterFor(sid_);
    }
    // 显式解绑（收口时用）：立刻清槽并放行析构 ⇒ 顺序敏感路径走这一条。
    void reset() {
        if (!active_) return;
        ClearFrameEmitterFor(sid_);
        active_ = false;
    }
    const std::string& sid() const { return sid_; }

private:
    std::string sid_;
    bool active_ = true;
};

// 16 个事件 emit 函数 —— 调用方在 AgentEventHandler 里用
void EmitContent(const std::string& sid, const std::string& text, int round_no, int idx,
                 double tps, bool last);
void EmitReasoning(const std::string& sid, const std::string& text, int round_no, int idx,
                   double tps, bool last);
// usage = 本轮 token 用量明细 JSON 原文（**只在轮结束时有值**；空 = 不带该字段）。
//   与落 roundlist.usage 的是同一份（agent 侧 Round::buildUsageJson 的产物）。
void EmitRound(const std::string& sid, int round_no, int max_rounds, const std::string& phase,
               const std::string& usage = std::string());
void EmitLog(const std::string& sid, const std::string& level, const std::string& text);
// 一次工具调用造成的「增量」四元组。
//   dl —— 行数**净**增量（新增 - 删除，可为负）：协议里 dl/db 的原义；
//   db —— 字节增量（after - before）；
//   al / rm —— 新增 / 删除行数（各自独立）：dl 看不出「加 3 删 1」，
//              工具卡的 ± chip 与「变更」页要的是这两个独立真值。
struct ToolDelta {
    int       dl = 0;
    long long db = 0;
    int       al = 0;
    int       rm = 0;
};

// tool 事件：一次工具调用落地。
// round_no / step_id 标识「本轮第几步」—— 前端用它把 diff 事件对回这次调用。
// delta 是本次改动的增量四元组（没有真值时各字段为 0，前端渲染 "—" 而不是编数）。
// running=true = 本次调用**正在进行**（结果未出）；结果到达时发第二条 running=false，
// 两条的 (round_no, step_id) 相同 ⇒ 前端按这个键把「运行中」替换成「已完成/失败」。
// err = 失败原因（成功时传空串）—— 与 output **分开**：失败的工具常常「没输出但有原因」。
// note = 悬浮框正文（调度工具的任务书；空 = 不显示悬浮框）。
// sub_rounds = 关联子 Agent 的轮次数（0 = 不是调度工具）；卡头显示「(rN) N rounds」。
// is_scheduler = 本工具会不会派生子 Agent（工具自己声明）⇒ 前端据此画子 Agent 区、藏入参。
// tag = 本次调用的短唯一标签（去重键；空 = 不带）⇒ 与落库的 toolcalls.tag 同一个值。
void EmitTool(const std::string& sid, const std::string& action, const std::string& target,
              const std::string& params_json, const std::string& output, bool ok,
              long long ms, int round_no = 0, int step_id = 0,
              const ToolDelta& delta = ToolDelta(), bool running = false,
              const std::string& err = std::string(),
              const std::string& note = std::string(), int sub_rounds = 0,
              bool is_scheduler = false, const std::string& tag = std::string());
void EmitReq(const std::string& sid, const std::string& model);
void EmitFinish(const std::string& sid, bool ok, const std::string& summary,
                const std::string& err, int exit_code);
void EmitIdle(const std::string& sid);
void EmitError(const std::string& sid, const std::string& msg);
void EmitProgress(const std::string& sid, const std::string& label, int cur, int total);
void EmitMode(const std::string& sid, const std::string& mode_name);
void EmitAttention(const std::string& sid, const std::string& kind, bool sound);
// compress：内部机制（上下文压缩）进行中 —— state = start | end，label = 界面文案。
void EmitCompress(const std::string& sid, const std::string& state, const std::string& label);
// session_meta：会话元信息广播（LLM 自动标题落库后发一次）。
// sid=会话 id(=conversationId) / title=会话标题 / msgs=消息条数 / upd=最后更新时刻(epoch 秒)。
void EmitSessionMeta(const std::string& sid, const std::string& title, int msgs, long long upd);
// tasksteps：本轮 LLM 自报的步骤清单原文（`<section tp=tasksteps>`）。
// 🔴 协议层编码器早就位、前端 reducer 也早就有 case 'tasksteps'，但**发射端从未接**
//   ⇒ 前端当前会话拿不到步骤清单，步骤卡退化成「工具名列表」。
void EmitTaskSteps(const std::string& sid, const std::string& raw);
// diff：一次工具调用产生的**逐行**变更（与 tool 事件并行发：tool 在前、本条在后）。
// round_no / step_id 与 tool 事件的同名字段同值 ⇒ 前端可按「轮次+步号」把两者配对。
// hunks 为空时不发（没算出逐行内容就不发，前端据此显示「只报增删行数」）。
void EmitDiff(const std::string& sid, int round_no, int step_id, const std::string& file,
              bool truncated, const std::vector<agent::uipc::DiffHunkWire>& hunks);

// subagent：子 Agent 的实时事件（走**父会话**通道；父 sid = w.sid）。
// parent_round / step_id 定位到父会话里那张调度工具卡；sub_round 是子 Agent 自己的轮号。
void EmitSubAgent(const agent::uipc::SubAgentWire& w);

}  // namespace midware