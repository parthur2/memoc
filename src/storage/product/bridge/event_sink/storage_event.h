// product/bridge/event_sink/storage_event.h —— StorageEvent 统一定义
// 业务事件 → 落库桥的统一数据结构。Agent 业务事件经本层归一化,
// 路由表(event_to_store.yaml)再把每种 event 派发到对应 store.method。
#pragma once

#include <string>

#include "infra/entity/context.h"

namespace agent::storage::product::bridge {

// 23 种事件:每个对应 event_to_store.yaml 里的一项 mapping。
// 新增事件先加枚举,再在 yaml 加 mapping(单一来源),不要在 cpp 里写 if-else。
enum class StorageEventKind {
    RoundEnvelope,         // round 信封(开启一轮): ensure roundlist 行
    RoundLLMFinished,      // LLM 流结束: 补 roundlist(systemmsg/usermsg/usage/perf)
    RoundToolCallsReported, // 整轮工具调用: roundlist.toolcalls
    RoundSectionReported,   // 整轮 section 协议块: roundlist.section
    RoundUsageReported,     // 整轮 token 用量明细(JSON): roundlist.usage
    RoundCompressedCtxReported, // 压缩后实际发给模型的上下文: roundlist.compressed_ctx
    RoundErrorReported,     // 本轮错误信息: roundlist.error（空串 = 本轮正常）
    RoundCompressReported,  // 压缩标签行(rtype=1): 内部压缩那次 LLM 调用的请求/响应原文
    ReasoningDelta,        // 思考增量: appendThink
    ContentDelta,          // 内容增量: appendContent
    ToolCallReported,      // 工具调用落盘: toolcalls.append(完整 tc spec)
    ToolResultReported,    // 工具结果落盘: toolcalls.append(完整 tc spec, 填 output)
    LogReported,           // 日志行: oplogs.append
    SessionStatusChanged,  // 会话状态变更: session.updateStatus
    RoundFinished,         // round 结束(写 assistant message)
    UserMessageReported,   // 用户消息落库: message.append(role=user)
    FileChangesReported,   // 文件改动 XML: message.setFileChanges
    TaskStepsReported,     // 步骤 XML: message.setTaskSteps
    TitleReported,         // 会话标题: session.renameSession
    SubagentStarted,       // 子 agent 开始: subagent.create
    SubagentFinished,      // 子 agent 完成: subagent.setResult
    SubagentStateChanged,  // 子 agent 状态变更: subagent.setState
    SubagentFileChanges,   // 子 agent 文件改动: subagent.setFileChanges
};

// 所有事件合一的 payload。任意字段可空;具体 kind 用到的字段见 event_to_store.yaml。
struct StorageEvent {
    StorageEventKind kind = StorageEventKind::RoundEnvelope;

    // 上下文(必备:project_id/conversation_id/round_id;每条 event 必填)
    agent::infra::AgentContext ctx;

    // 通用文本字段
    std::string text;          // 增量文本(ReasoningDelta/ContentDelta)

    // 工具调用字段(ToolCallReported/ToolResultReported)
    std::string tool_call_id;
    // 🔴 本次调用的短唯一标签（去重键）：与实时事件带的是**同一个**标签 ⇒ 前端按标签去重。
    std::string tool_tag;
    std::string tool_name;
    std::string tool_input;    // JSON
    std::string tool_output;
    long long   tool_duration_ms = 0;
    bool        tool_ok = true;
    std::string tool_error;

    // 日志字段(LogReported)
    std::string log_level;
    std::string log_msg;

    // round 字段(RoundEnvelope/RoundLLMFinished)
    std::string model_id;
    std::string systemmsg;
    std::string usermsg;
    long long   usage_tokens = 0;
    double      performtk    = 0.0;
    int         subid        = 0;   // 子 agent round 序号;主会话始终 0

    // 文件改动 / 步骤 XML
    std::string file_changes_xml;
    std::string tasksteps_xml;

    // 整轮工具调用(JSON 数组) / 整轮 section 协议块(归一 XML) / 整轮 token 用量明细(JSON)
    std::string round_toolcalls;
    std::string round_section;
    std::string round_usage;
    std::string round_compressed_ctx;   // 压缩后实际发给模型的上下文(没压 = 空串)
    std::string round_error;            // 本轮错误信息(LLM 失败 / 连续无完成信号等;空串 = 本轮正常)

    // ---- 压缩标签行(RoundCompressReported)----
    // 🔴 本 kind 里的 systemmsg/usermsg 是**内部压缩那次 LLM 调用**的请求原文
    //    （不是会话本轮的 system/user）；round_usage 是内部调用的用量 JSON
    //    （额外带 compress 统计段：压缩前上下文字节数 / 被压素材字节数 / 摘要字节数）。
    std::string round_compress_think;    // 内部 LLM 的思考
    std::string round_compress_content;  // 内部 LLM 返回的摘要原文

    // 会话字段(SessionStatusChanged/TitleReported)
    std::string title;
    int         session_status = 0;

    // subagent 字段
    long long   sub_id = 0;
    long long   sub_agent_id = 0;    // 子 agent 用的 Agent（registry.db.agentlist.agent_id）
    long long   sub_modelid = 0;     // 子 agent 用的模型（registry.db.models.mid）
    int         sub_runstatus = 0;   // 子 agent 运行状态：0=已创建 1=运行中 2=已完成 3=失败 4=已中断可恢复
    std::string sub_errormsg;        // 子 agent 失败原因
    std::string sub_file_changes;    // 子 agent 文件改动清单（<changelist> XML 原文）
    std::string sub_title;
    std::string sub_message;
    std::string sub_summary;
    std::string sub_result;
    std::string sub_result_summary;

    // message 字段
    long long   message_id = 0;
    std::string round_content;       // RoundFinished 时, assistant 完整 content
    std::string role;                // message role(默认 "assistant")
    std::string result_summary;
};

}  // namespace agent::storage::product::bridge
