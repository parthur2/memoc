// product/event/agent_event.h —— 业务事件(Agent 内部事件总线)
// infra 不知道 AgentEvent 存在：infra 只发 LlmChunk，Round 翻译成 AgentEvent 再 publish。
#pragma once

#include <string>
#include <variant>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/round.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"  // ToolResult 放 entity 层(避开 product → tools_manager 的违规)

namespace agent::product {

enum class AgentEventKind {
    RoundStart,          // 轮次开始(Core 发布;RoundEvent 同义,带 begin=true)
    RoundEnd,            // 轮次结束
    ReasoningDelta,      // 思考增量(phase 7: 加 round/idx/tps/last)
    TextDelta,           // 内容增量(phase 7: 加 round/idx/tps/last)
    ToolCallStart,       // 工具调用开始(name/id 已知)
    ToolCallDelta,       // 工具调用增量(参数流式)
    ToolExecuting,       // 工具正在执行(phase 7: 新增)
    ToolResult,          // 工具执行结果
    GuardWarn,           // 守卫警告(phase 7: 加 kind/sound)
    GuardAbort,          // 守卫中断

    // ---- phase 7 新增 8 种 ----
    Token,               // 单 token 流(给前端打字机效果;last 标志本轮最后 token)
    Log,                 // 日志行(level + msg)
    Step,                // 工具步骤完成(rich Step;midware enrich 字段后投递)
    RoundEvent,          // 轮开始/结束(带 max_rounds + begin;替代 RoundStart/RoundEnd 单一标志)
    Progress,            // 长任务进度(label + cur + total;total==0=不确定)
    Mode,                // 会话模式变更(空 = 无模式)
    Attention,           // 用户提醒(kind=done/question/error;+sound)
    Compress,            // 内部机制进行中(上下文压缩:state=start/end)
};

// 日志条目
struct LogLine {
    std::string level;         // "info" / "warn" / "error"
    std::string msg;           // 日志内容
};

// 进度
struct Progress {
    std::string label;
    int cur = 0;
    int total = 0;
};

// 模式
struct Mode {
    std::string name;          // 空串 = 无模式
};

// 提醒
struct Attention {
    std::string kind;          // "done" / "question" / "error"
    bool sound = false;
};

// 内部机制状态（上下文压缩）：一对开关，驱动界面「正在压缩上下文..」提示。
struct Compress {
    std::string state;         // "start" = 开始压缩 / "end" = 压缩结束
    std::string label;         // 界面文案（如「正在压缩上下文」）
};

struct AgentEvent {
    AgentEventKind kind = AgentEventKind::RoundStart;
    agent::infra::AgentContext ctx;

    // 文本流公共字段
    std::string                       text_delta;
    // 工具调用公共字段
    agent::infra::ToolCall            tool_call;
    agent::infra::ToolResult          tool_result;
    // 轮次结果
    agent::infra::Round               round;

    // ---- phase 7 新增 ----
    // TextDelta / ReasoningDelta / Token 共用
    int        round_no    = 0;       // 所属 round
    int        chunk_index = 0;       // 本 round 内序号
    double     tps         = 0.0;     // 每秒 token
    bool       last        = false;   // 本 round 最后一个 chunk

    // RoundEvent 字段
    int        max_rounds  = 0;
    bool       begin       = false;

    // GuardWarn 字段
    std::string guard_category;
    // 🔴 错误**详情**（GuardAbort 时填）。guard_category 只是分类（"llm_error"），
    //    光有分类用户看不出发生了什么 —— 服务端在**流里**报错时（HTTP 200 + SSE
    //    错误段）详情是唯一的信息来源（如 "Context size has been exceeded."）。
    std::string guard_detail;
    bool        guard_sound = false;

    // Log 字段
    LogLine     log;

    // Progress 字段
    Progress    progress;

    // Mode 字段
    Mode        mode;

    // Attention 字段
    Attention   attention;

    // Compress 字段
    Compress    compress;
};

}  // namespace agent::product
