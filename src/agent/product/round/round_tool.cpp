// product/round/round_tool.cpp —— Round 单轮执行的「工具执行 → 输出构造 → 消息回填」阶段。
#include "product/round/round_exec.h"

#include "infra/infra.h"
#include "product/agent.h"
#include "product/subagent/sub_agent_tracker.h"
#include "product/support/error_oplog.h"
#include "storage/product/bridge/event_sink/storage_event.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"
#include "support/json_mini.h"
#include "support/section_text.h"
#include "support/shortid.h"

#include <chrono>
#include <cmath>

namespace agent::product {
namespace rounddetail {

namespace {

using agent::product::roundusage::buildUsageJson;
using agent::product::roundusage::dumpToolCallsJson;
using agent::product::roundusage::lastUserMsg;

// 子 Agent 的改文件工具:取入参里的 path(取不到 ⇒ 空串 = 不跟踪)。
std::string mutatingPath(const agent::infra::ToolCall& tc) {
    if (!memoc::util::isFileMutatingAction(tc.name)) return std::string();
    try {
        const json_mini::Value args = json_mini::parse(tc.arguments_json.empty() ? "{}"
                                                                                  : tc.arguments_json);
        const json_mini::Value* p = args.get("path");
        return p ? p->asString() : std::string();
    } catch (...) {
        return std::string();
    }
}

// 工具执行前:发 ToolExecuting 事件 + 落 ToolCallReported(input 一到位即报)。
void prepareToolCall(const agent::infra::AgentContext& ctx, const agent::infra::ToolCall& tc,
                     std::string* err) {
    using agent::storage::product::bridge::StorageEvent;
    using agent::storage::product::bridge::StorageEventKind;
    using agent::storage::product::bridge::StorageEventSink;
    // 发布 ToolExecuting(phase 7 新增)
    {
        AgentEvent e;
        e.kind = AgentEventKind::ToolExecuting;
        e.ctx = ctx;
        e.round_no = ctx.round_id;
        e.tool_call = tc;
        busOf(ctx).publish(e);
    }
    // 落库:ToolCallReported(input 一到位即报;output/duration 在执行完用 ToolResultReported 补)
    {
        StorageEvent ev;
        ev.kind = StorageEventKind::ToolCallReported;
        ev.ctx = ctx;
        ev.subid = (int)ctx.sub_id;
        ev.tool_call_id = tc.id;
        ev.tool_tag = tc.label;
        ev.tool_name = tc.name;
        ev.tool_input = tc.arguments_json;
        ev.tool_duration_ms = 0;
        ev.tool_ok = true;
        StorageEventSink::instance().consume(ev, err);
    }
}

// 工具执行后:发 ToolResult 事件 + 落 ToolResultReported + 失败写 error 级 oplogs。
void finishToolCall(const agent::infra::AgentContext& ctx, const agent::infra::ToolCall& tc,
                    std::string* err) {
    using agent::storage::product::bridge::StorageEvent;
    using agent::storage::product::bridge::StorageEventKind;
    using agent::storage::product::bridge::StorageEventSink;
    // 发布 ToolResult
    {
        AgentEvent e;
        e.kind = AgentEventKind::ToolResult;
        e.ctx = ctx;
        e.round_no = ctx.round_id;
        e.tool_call = tc;
        e.tool_result.ok = tc.ok;
        e.tool_result.output = tc.result;
        e.tool_result.error = tc.error;
        e.tool_result.duration_ms = tc.duration_ms;
        e.tool_result.meta = tc.meta;
        busOf(ctx).publish(e);
    }
    // 落库:ToolResultReported(完整 spec)
    {
        StorageEvent ev;
        ev.kind = StorageEventKind::ToolResultReported;
        ev.ctx = ctx;
        ev.subid = (int)ctx.sub_id;
        ev.tool_call_id = tc.id;
        ev.tool_tag = tc.label;
        ev.tool_name = tc.name;
        ev.tool_input = tc.arguments_json;
        ev.tool_output = tc.result;
        ev.tool_duration_ms = tc.duration_ms;
        ev.tool_ok = tc.ok;
        ev.tool_error = tc.error;
        StorageEventSink::instance().consume(ev, err);
    }
    // 🔴 工具失败 ⇒ 写一条 **error 级** oplogs(之前只有 info 级 ⇒ 「警告/错误」页签取不到失败记录)。
    if (!tc.ok) {
        const std::string reason = tc.error.empty() ? std::string("(无原因)") : tc.error;
        // 🔴 统一走 error_oplog ⇒ 补上**原因分类**（超时/4xx/5xx/网络/配置/错误）。
        //    中断=否 —— 工具失败默认**回传 LLM 自愈**，不中断整个 agent。
        agent::product::support::logError(ctx, "tool.exec",
                                          "[工具失败] " + tc.name + "：" + reason, false);
    }
}

// 构造 round 输出:基础字段(轮号 / 正文 / 工具调用 / token 消耗 / 速度)。
void fillRoundCore(const agent::infra::AgentContext& ctx, RoundState* state,
                   agent::infra::Round* round_out) {
    auto& st = emitState();
    round_out->round_id = ctx.round_id;
    round_out->assistant.role = agent::infra::MessageRole::Assistant;
    round_out->assistant.content = std::move(state->assistant_text);
    round_out->assistant.thinking = std::move(state->assistant_think);
    // assistant 消息要带上本轮的工具调用:下一轮请求里 tool 结果按 tool_call.id
    // 对应回 assistant 的 tool_calls,不带就报 "tool result's tool id not found"。
    round_out->assistant.tool_calls = state->tool_calls;
    round_out->tool_calls = std::move(state->tool_calls);
    // 整轮工具调用 + section 协议块(落 roundlist.toolcalls / .section 两列)
    round_out->toolcalls_json = dumpToolCallsJson(round_out->tool_calls);
    round_out->section_xml = memoc::util::section::extractAll(round_out->assistant.content);
    round_out->model_id = ctx.llm.model;
    // token 消耗 / 速度(performtk = 输出 token / **解码**秒数,2 位小数)
    // 🔴 分母用解码时长(首 token→末 token)，与界面「tok/s」同口径；
    //    旧口径用整轮墙钟(含 TTFT) ⇒ 读数被首字延迟拖低。
    const long long ttft_ms = (st.t_first_ms > 0) ? (st.t_first_ms - state->llm_t0_ms) : 0;
    const long long decode_ms =
        (st.t_first_ms > 0 && st.t_last_ms > st.t_first_ms) ? (st.t_last_ms - st.t_first_ms) : 0;
    const long long speed_ms = decode_ms > 0 ? decode_ms : state->latency_ms;
    state->ttft_ms = ttft_ms;
    state->decode_ms = decode_ms;
    round_out->usage_tokens = state->usage.total;
    round_out->completion_tokens = state->usage.completion;
    round_out->latency_ms = state->latency_ms;
    // 本轮异常标记：与「模型自然收尾」区分开（落库形态一样，只有这个标记不同）。
    round_out->failed = state->failed;
    round_out->error = state->error;
    // 本轮 LLM 重试次数（观测用：重试用尽仍失败时能看出重发了几次）。
    round_out->llm_retries = state->llm_retries;
    // 本轮是否给出了显式完成信号 ⇒ 上层据此区分「任务完成」与「还没做完 ⇒ 该续轮」。
    round_out->completed = state->completed;
    // 本轮判定为异常收尾 ⇒ 上层据此起收尾轮（只交总结 + 摘要）。
    round_out->needs_closing = state->needs_closing;
    round_out->performtk = (speed_ms > 0 && state->usage.completion > 0)
        ? std::round((double)state->usage.completion / ((double)speed_ms / 1000.0) * 100.0) / 100.0
        : 0.0;
}

// 构造 round 输出:实际发出的 system / user、压缩后上下文、本轮 usage 明细。
void fillRoundTexts(const agent::infra::AgentContext& ctx, RoundState* state,
                    agent::infra::Round* round_out) {
    // 实际发出的 system / user(落库 roundlist.systemmsg / usermsg):usermsg = **本轮送进模型的
    // 完整输入上下文**(不含 system)，用的是**压缩前**的 raw_ctx_text(压缩后的落 compressed_ctx)。
    round_out->system_msg = state->req.system_prompt;
    round_out->user_msg = state->raw_ctx_text;
    // 压缩后的完整上下文（内部机制压缩过才有；没压 = 空串）
    round_out->compressed_ctx = state->compressed_ctx;
    // 本轮 usage 明细(落 roundlist.usage)。🔴 user_tokens 口径 = **本轮新增用户消息**的 token
    //    (见 round_usage.md)⇒ 用最后一条 user 消息，不是上面那整段输入上下文。
    round_out->usage_json = buildUsageJson(ctx, state->usage, lastUserMsg(state->req.messages),
                                            round_out->tool_calls, state->latency_ms,
                                            state->ttft_ms, state->decode_ms);
}

// 构造 round 输出:压缩标签行载荷（落 roundlist 且 rtype=1）。
void fillRoundCompress(const agent::infra::AgentContext& ctx, RoundState* state,
                       agent::infra::Round* round_out) {
    // 压缩标签行载荷（落 roundlist 且 rtype=1）：**内部压缩那次 LLM 调用**的收发原文
    //    (systemmsg/usermsg = 发出去的;content/think = 收回来的)。
    if (!state->comp_result.compressed) return;
    agent::product::roundusage::UsageAcc cusage;
    cusage.onUsage(state->comp_result.llm_usage);
    cusage.fallbackByText(state->comp_result.summary);
    // performtk 口径与普通轮一致：输出 token ÷ **解码**秒数（decode 不可用才回落墙钟）。
    const long long cspeed_ms =
        state->comp_result.llm_decode_ms > 0 ? state->comp_result.llm_decode_ms
                                             : state->comp_result.llm_latency_ms;
    round_out->compress.valid = true;
    round_out->compress.model_id = ctx.llm.model;
    round_out->compress.systemmsg = state->comp_result.llm_system;
    round_out->compress.usermsg = state->comp_result.llm_user;
    round_out->compress.think = state->comp_result.llm_think;
    round_out->compress.content = state->comp_result.summary;
    round_out->compress.usage_tokens = cusage.total;
    round_out->compress.performtk =
        (cspeed_ms > 0 && cusage.completion > 0)
            ? std::round((double)cusage.completion / ((double)cspeed_ms / 1000.0) * 100.0) / 100.0
            : 0.0;
    round_out->compress.usage_json = agent::product::roundusage::buildCompressUsageJson(
        ctx, cusage, state->comp_result.llm_latency_ms, state->comp_result.ctx_bytes,
        state->comp_result.material_bytes, state->comp_result.summary_bytes,
        state->comp_result.targets);
}

}  // namespace

// 4. 工具执行(并发:每个工具独立调 ToolsManager.execute)
void execTools(const agent::infra::AgentContext& ctx, RoundState* state, std::string* err) {
    int tool_seq = 0;
    // 🔴 只有**子 Agent** 的改文件工具进收集器:主会话的改动清单由 midware 侧收集
    //    (口径见 midware/_util/changelist_xml.cpp),两处都收会重复。
    const bool track_changes = ctx.is_sub_agent;
    for (size_t i = 0; i < state->tool_calls.size(); ++i) {
        auto& tc = state->tool_calls[i];
        // 🔴 已取消 ⇒ 不再启动后续工具（正在跑的那个等它自己结束）。
        //    否则模型一口气派 5 个工具，用户点了停止还会连着跑 5 个。
        if (auto* sess = Agent::instance().getSession(ctx.session_id);
            sess && sess->cancelRequested()) {
            state->stopped_by_cancel = true;
            // 未执行的工具必须清掉：留着会落库成「有工具调用但没有工具结果」的幽灵卡。
            state->tool_calls.erase(state->tool_calls.begin() + i, state->tool_calls.end());
            break;
        }
        ++tool_seq;
        // 🔴 打唯一短标签（去重键）：**执行前**在内存里生成 ⇒ 事件先发、落库随后，
        //    两边用的是同一个标签（不依赖落库回包 ⇒ 不存在「先入库再显示工具」）。
        if (tc.label.empty()) tc.label = memoc::util::shortUuid();
        prepareToolCall(ctx, tc, err);
        auto t0 = std::chrono::steady_clock::now();
        const long long start_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count();
        const std::string changed = track_changes ? mutatingPath(tc) : std::string();
        if (!changed.empty()) {
            subagent::trackerFor(ctx.session_id).snapshotBefore(changed, tc.name);
        }
        auto result = agent::infra::Infra::instance().tools().execute(ctx, tc);
        auto t1 = std::chrono::steady_clock::now();
        tc.ok = result.ok;
        tc.result = result.output;
        tc.error = result.error;
        tc.meta = result.meta;
        tc.duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        if (!changed.empty()) {
            subagent::trackerFor(ctx.session_id).collectAfter(changed, tc.name, tc.ok,
                                                              tc.duration_ms);
        }
        // 工具调用日志：llm_tool.jsonl 一行（product 层走 Infra 总入口，不直接 include infra/llm）
        agent::infra::Infra::instance().llm().logToolCall(ctx, (int)ctx.round_id, tool_seq, tc, start_ms);
        finishToolCall(ctx, tc, err);
    }
}

// 构造 round 输出(整轮一份,轮末由 RoundPersister 落库)。
void fillRoundOutput(const agent::infra::AgentContext& ctx, RoundState* state,
                     agent::infra::Round* round_out) {
    fillRoundCore(ctx, state, round_out);
    fillRoundTexts(ctx, state, round_out);
    fillRoundCompress(ctx, state, round_out);
}

// 回填 messages_out:压缩后的历史 + 本轮 assistant + 工具结果信封。
void fillMessagesOut(const agent::infra::AgentContext& ctx, RoundState* state,
                     const std::vector<agent::infra::Message>& messages_in,
                     agent::infra::Round* round_out,
                     std::vector<agent::infra::Message>* messages_out) {
    *messages_out = messages_in;
    // 🔴 压缩过的历史要**回填会话**(否则下一轮又从原文重来 ⇒ 上下文永远不缩小)。
    // 🔴 压缩是**整轮替代** ⇒ 条数会变 ⇒ 不能按偏移搬 content，要整段换进去(去掉构建期前缀)。
    if (!state->compressed_messages.empty() &&
        state->compressed_messages.size() > state->hist_prefix) {
        messages_out->assign(state->compressed_messages.begin() + state->hist_prefix,
                              state->compressed_messages.end());
    }
    // 🔴 取消的轮次**不回灌**正文与工具信封：半截 tool_call 没有对应的工具结果，
    //    回灌进历史 ⇒ 下一轮请求里 assistant 带 tool_calls 却没有 tool result ⇒ 服务端 400。
    if (state->stopped_by_cancel) return;
    if (round_out && !state->failed) messages_out->push_back(round_out->assistant);
    // 工具结果回灌给模型时套一层「信封」（轮号 + 序号 + 工具名 + 参数 + 状态 + 耗时 + 原文）。
    // 🔴 只改**发给 LLM 的这份**；落库的 toolcalls.output 仍是干净原文。
    // 🔴 轮号用 ctx.round_id（会话累计轮号）⇒ 跨轮不撞号(模型分不清「本轮第几个」)。
    const int tool_total = round_out ? (int)round_out->tool_calls.size() : 0;
    int tool_seq = 0;
    for (const auto& tc : round_out->tool_calls) {
        ++tool_seq;
        messages_out->push_back(agent::infra::Infra::instance().llm().buildToolMessage(
            ctx, tc, (int)ctx.round_id, tool_seq, tool_total));
    }
}

// 5b. 落库:轮次结束日志(oplogs)—— 记工具数与正文长度,便于事后回看
void logRoundEnd(const agent::infra::AgentContext& ctx, agent::infra::Round* round_out) {
    const size_t tool_n = round_out ? round_out->tool_calls.size() : 0;
    const size_t text_n = round_out ? round_out->assistant.content.size() : 0;
    sinkLog(ctx, "[轮次结束] round=" + std::to_string(ctx.round_id) +
                     " 工具数=" + std::to_string(tool_n) +
                     " 正文长度=" + std::to_string(text_n));
}

// 7. 发布 RoundEnd + RoundEvent(begin=false)
void publishRoundEnd(const agent::infra::AgentContext& ctx, agent::infra::Round* round_out) {
    AgentEvent e;
    e.kind = AgentEventKind::RoundEnd;
    e.ctx = ctx;
    if (round_out) e.round = *round_out;
    busOf(ctx).publish(e);

    AgentEvent re;
    re.kind = AgentEventKind::RoundEvent;
    re.ctx = ctx;
    re.round_no = ctx.round_id;
    re.begin = false;
    re.max_rounds = ctx.max_rounds > 0 ? ctx.max_rounds : agent::infra::kDefaultMaxRounds;
    busOf(ctx).publish(re);
}

}  // namespace rounddetail
}  // namespace agent::product
