// agent_event_handler.h —— AgentEventBus 订阅 + uipc 推 frame + 累加器 + Step enrich + toolcalls 落库
// 旧 midware/PlannerSink 的等价物,新架构:用 EventBus 订阅替代 IPlannerObserver 注入。
#pragma once
#include "../../agent/infra/entity/context.h"
#include "../../agent/infra/entity/log_paths.h"
#include "../../agent/infra/entity/tool_def.h"
#include "../../agent/infra/tool/toolsmanager/tools_manager.h"
#include "../../agent/product/event/agent_event.h"
#include "../../agent/product/event/agent_event_bus.h"
#include "../../agent/product/session/session.h"
#include "../../agent/product/subagent/sub_agent_stream.h"
#include "../_util/changelist_xml.h"
#include "../_util/midware.h"
#include "../_util/uipc_emit.h"
#include "../../utils/support/protocol_tag_filter.h"
#include "include/cef_frame.h"

#include <memory>
#include <unordered_map>
#include <vector>
#include <string>
#include <functional>

namespace midware {

// 工具元数据(查 ToolsManager.listForSession 拿,用于 thin Step enrich)
struct ToolMeta {
    std::string name;         // 工具名 (file_read / file_write / ...)
    std::string description;  // 中文描述 ("读取文件")
    std::string target_path;  // 卡头摘要取哪个入参(path / cmd / title …；工具自带声明)
    std::string note_path;    // 悬浮框取哪个入参(调度工具的任务书；空 = 不显示)
    bool        spawns_subagent = false;  // 本工具会不会派生子 Agent(工具自带声明)
};

// 一次文件改动的结果：增删行数 + 逐行块（供 diff 事件）。
// hunks 为空 = 没算出逐行内容（快照超限 / 文件太大）⇒ 只报增删行数，前端不画逐行块。
struct FileChangeOutcome {
    std::string path;                                    // 展示路径（./相对 或 绝对）
    std::string target;                                  // 与 tool 事件 target 同串（前端按路径配对）
    int         added = 0;                               // 增删行数：新增
    int         removed = 0;                             // 增删行数：删除
    long long   bytes_delta = 0;                         // 字节增量（after - before）
    bool        truncated = false;                       // 逐行内容被截断（超上限 / 快照缺失）
    std::vector<agent::uipc::DiffHunkWire> hunks;        // 逐行块
};

// 单 session 事件 handler —— 挂在 Session::events() 上
class AgentEventHandler {
public:
    AgentEventHandler(std::shared_ptr<SessionEntry> entry,
                      CefRefPtr<CefFrame> frame);
    ~AgentEventHandler();

    // 订阅 + 记 token;返回 tokens 列表(供调用方在 done 时 unsubscribe)
    std::vector<agent::product::AgentEventBus::Token> attach(
        agent::product::AgentEventBus& bus);

    // 主动解订阅(防止 midware handler 被 core.cpp 误清)
    void detach(agent::product::AgentEventBus& bus,
                const std::vector<agent::product::AgentEventBus::Token>& tokens);

    // 给外部的访问器 —— 累加结果查
    const std::string& assistantStreamText() const { return assistant_stream_text_; }
    const std::string& latestTaskstepsText() const { return latest_tasksteps_text_; }
    const std::string& fileChangesXml() const { return file_changes_xml_; }
    long long accUsageTokens() const { return acc_usage_tokens_; }
    long long accCompletionTokens() const { return acc_completion_tokens_; }
    long long accLatencyMs() const { return acc_latency_ms_; }
    bool guardAborted() const { return guard_aborted_; }
    // 本次 run 里是否有轮次因异常而中断（LLM 调用失败 / 连续无完成信号 / guard 中断）。
    // 🔴 与「模型自然收尾」区分：后者 tool_calls 为空但调用成功；前者必须让上层
    //    知道这次是**失败**，否则会被当成任务做完 ⇒ 收口并消费排队消息。
    bool lastRoundFailed() const { return last_round_failed_; }
    const std::string& lastRoundError() const { return last_round_error_; }
    // 「交接文本」：失败收口时留給用户的进度说明。
    // 🔴 优先用**压缩摘要**（内部 LLM 写的进度交接，最完整）⇒ 没有才用本轮正文。
    const std::string& handoffText() const { return handoff_text_; }

    // 子 Agent 的实时事件（来自 agent 层的转发器）⇒ 编码成 uipc 的 subagent 事件推给前端。
    void onSubAgentEvent(const agent::product::subagent::SubAgentEvent& ev);

public:
    // 事件 handler
    void onTextDelta(const agent::product::AgentEvent& e);
    void onReasoningDelta(const agent::product::AgentEvent& e);
    void onRoundStart(const agent::product::AgentEvent& e);
    void onRoundEnd(const agent::product::AgentEvent& e);
    void onRoundEvent(const agent::product::AgentEvent& e);
    void onToolCallStart(const agent::product::AgentEvent& e);
    void onToolExecuting(const agent::product::AgentEvent& e);
    void onToolResult(const agent::product::AgentEvent& e);
    void onLog(const agent::product::AgentEvent& e);
    void onGuardAbort(const agent::product::AgentEvent& e);
    void onProgress(const agent::product::AgentEvent& e);
    void onMode(const agent::product::AgentEvent& e);
    void onAttention(const agent::product::AgentEvent& e);
    void onCompress(const agent::product::AgentEvent& e);

    // helpers
    void appendAssistantText(const std::string& delta);
    void accumulateUsage(long long prompt_t, long long completion_t, long long ms);
    ToolMeta lookupToolMeta(const std::string& tool_name);
    // 会话工作目录(相对路径解析用);拿不到 → 空串
    std::string projectDir() const;
    // 改文件工具执行前:快照目标文件(算 +/- 行数用)
    void snapshotBeforeEdit(const agent::infra::ToolCall& tc);
    // 改文件工具执行后:算增删行数 + 大小 + mtime,收进 changelist;
    // 同时把逐行块填进 out(供 diff 事件发射)。
    void collectFileChange(const agent::infra::ToolCall& tc, bool ok, long long ms,
                           FileChangeOutcome* out);
    // 本轮内该工具调用的步号(1 起)。没登记过就现场登记一个(保底不会撞号)。
    int stepIdOf(const std::string& tool_call_id);
    // 子 Agent 的轮次数(按调度工具调用 id 取;没有对应子 Agent ⇒ 0)。
    int subRoundsOf(const std::string& tool_call_id);

    std::shared_ptr<SessionEntry> entry_;
    CefRefPtr<CefFrame> frame_;
    std::string assistant_stream_text_;
    std::string latest_tasksteps_text_;
    std::string latest_reasoning_text_;     // 不入库,只用于本轮观测
    long long acc_usage_tokens_ = 0;
    long long acc_completion_tokens_ = 0;
    long long acc_latency_ms_ = 0;
    int cur_round_ = 0;
    int max_rounds_ = 0;
    // 本轮内的工具调用步号计数器(每次调用 +1)。
    int step_counter_ = 0;
    bool guard_aborted_ = false;
    bool last_round_failed_ = false;    // 有轮次 LLM 调用失败
    std::string last_round_error_;      // 失败原因
    // 交接文本：失败时给用户看的进度说明（优先压缩摘要，其次本轮正文）。
    std::string handoff_text_;

    // changelist 收集(onToolResult 时按 isFileMutatingAction 过滤,detach 时聚合)
    std::vector<FileChangeItem> file_changes_;
    std::string                 file_changes_xml_;

    // 改文件工具执行前的文件快照(tool_call_id → 快照);算 +/- 行数用
    struct FileSnapshot {
        std::string abs_path;    // 绝对路径
        std::string content;     // 改动前内容(超限则为空,只按行数净值兜底)
        int         lines = 0;   // 改动前行数
        bool        has_content = false;
        // 文件改动前**是否存在**：不存在 ⇒ 改动前内容为空 ⇒ 整份文件都是新增行，
        // 逐行块可算（不需要快照内容）；存在但内容超限 ⇒ 算不出逐行块，只能报行数净值。
        bool        existed = false;
    };
    std::unordered_map<std::string, FileSnapshot> file_snaps_;
    // 快照对比:算增删行数 + 逐行块,填进 item 与 out(供 diff 事件发射)。
    // snap:改动前快照;after:改动后内容;raw_path:工具参数里的原始路径;
    // item:出参(本次改动条目);out:出参(diff 事件载荷,可空)。
    void fillDiffFromSnapshot(const FileSnapshot& snap, const std::string& after,
                              const std::string& raw_path, FileChangeItem* item,
                              FileChangeOutcome* out);

    // tool_call_id -> 完整 ToolCall(等 ToolResult 来了 pair)
    std::unordered_map<std::string, agent::infra::ToolCall> pending_tcs_;
    // tool_call_id -> 步号(把工具调用与 diff 事件配对)
    std::unordered_map<std::string, int> tool_step_ids_;
    // tool_call_id -> (父会话轮号, 步号)：子 Agent 的实时流靠它定位到**那张工具卡**。
    std::unordered_map<std::string, std::pair<int, int>> tool_slots_;
    // 子 Agent 的实时轮次计数(subid -> 已见轮数)：卡头要显示「(rN) N rounds」。
    std::unordered_map<long long, int> sub_rounds_;
    // 调度工具调用 id -> 子 Agent 标识：一个 agent_spawn 卡对应多个 subid。
    std::unordered_map<std::string, long long> sub_ids_;

    // 流式协议标签过滤:agent yaml 的 resultsummary 开关打开后,模型会用
    // <resultsummary>…</resultsummary> 包裹最终总结 —— 标签不能漏进气泡(内容要留)。
    memoc::util::ProtocolTagFilter tag_filter_{std::vector<std::string>{"resultsummary"}};
};

}  // namespace midware
