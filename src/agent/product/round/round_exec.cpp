// product/round/round_exec.cpp —— Round 单轮执行的「请求组装 → 压缩 → 流式」阶段。
#include "product/round/round_exec.h"

#include "infra/infra.h"
#include "product/agent.h"
#include "product/prompt/prompt.h"
#include "product/support/error_oplog.h"
#include "storage/product/bridge/event_sink/storage_event_sink.h"

#include <chrono>

namespace agent::product {
namespace rounddetail {

namespace {

// Prompt 目标:同样按 ctx.session_id 定位(Prompt 本身无状态,但保持取用口一致)。
Prompt& promptOf(const agent::infra::AgentContext& ctx) {
    if (!ctx.session_id.empty()) {
        if (auto* s = Agent::instance().getSession(ctx.session_id)) return s->prompt();
    }
    return Agent::instance().prompt();
}

// 工具调用分片的归并键优先级:index > id > name(流式分片只有首个 delta 带 id/name)
agent::infra::ToolCall& mergeSlot(std::vector<agent::infra::ToolCall>* tool_calls,
                                  const agent::infra::ToolCall& tc) {
    if (tc.index >= 0) {
        for (auto& t : *tool_calls) if (t.index == tc.index) return t;
    }
    if (!tc.id.empty()) {
        for (auto& t : *tool_calls) if (t.id == tc.id) return t;
    }
    if (!tc.name.empty()) {
        for (auto& t : *tool_calls) {
            if (t.name == tc.name && t.arguments_json.empty()) return t;
        }
    }
    tool_calls->push_back({});
    return tool_calls->back();
}

// 「思考超长」检测：只吐思考、没有正文也没有工具调用，持续超过 think_timeout_ms ⇒ 判死循环。
// 🔴 判据是「**纯思考段**的时长」：模型一旦吐出正文或发起工具调用就重新计时。
// 参数：ctx = 会话上下文；state = 本轮状态（就地改）；c = 刚到的分片。
void checkThinkTimeout(const agent::infra::AgentContext& ctx, RoundState* state,
                       const agent::infra::LlmChunk& c) {
    using Kind = agent::infra::LlmChunk::Kind;
    if (ctx.think_timeout_ms <= 0) return;
    if (state->think_timeout) return;
    // 出现正文或工具调用 ⇒ 模型在正常干活，本轮不再按「思考超时」判定。
    if (c.kind == Kind::TextDelta || c.kind == Kind::ToolCallDelta || c.kind == Kind::ToolCallComplete) {
        state->think_only_since_ms = 0;
        return;
    }
    if (c.kind != Kind::ReasoningDelta) return;
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch()).count();
    if (state->think_only_since_ms == 0) {
        state->think_only_since_ms = now;
        return;
    }
    if (now - state->think_only_since_ms < ctx.think_timeout_ms) return;
    state->think_timeout = true;
    if (ctx.stream_abort) ctx.stream_abort->store(true);
}

// 处理一个 LlmChunk:累加正文/思考/用量/工具调用分片,并 publish 事件。
void applyChunk(const agent::infra::AgentContext& ctx, const agent::infra::LlmChunk& c,
                RoundState* state) {
    using Kind = agent::infra::LlmChunk::Kind;
    // 协作式 cancel 加速:每 chunk 前再查一次,真就立即 stop stream
    if (auto* sess = Agent::instance().getSession(ctx.session_id);
        sess && sess->cancelRequested()) {
        state->stopped_by_cancel = true;
        // 🔴 必须同时置 stream_abort:只丢 chunk 的话,HTTP 读流会继续读到服务端吐完整段响应
        //    ⇒ 点了停止还要等整段生成(与「思考超长」掐流同一机制)。
        if (ctx.stream_abort) ctx.stream_abort->store(true);
        return;
    }
    // 预判:Done 时 last=true;其它先按 last=false 发,等 streamChat 结束再回填
    bool last = (c.kind == Kind::Done);
    switch (c.kind) {
        case Kind::ReasoningDelta:
            state->assistant_think += c.text;
            break;
        case Kind::TextDelta:
            state->assistant_text += c.text;
            break;
        case Kind::Usage:
            state->usage.onUsage(c.usage);
            break;
        case Kind::ToolCallDelta:
        case Kind::ToolCallComplete: {
            auto& slot = mergeSlot(&state->tool_calls, c.tool_call);
            if (c.tool_call.index >= 0) slot.index = c.tool_call.index;
            if (!c.tool_call.id.empty()) slot.id = c.tool_call.id;
            if (!c.tool_call.name.empty()) slot.name = c.tool_call.name;
            slot.arguments_json += c.tool_call.arguments_json;
            break;
        }
        default: break;
    }
    publishChunk(ctx, c, last);
    checkThinkTimeout(ctx, state, c);
}

}  // namespace

// 轮次起始:初始化 sink、重置 chunk 累加、发 RoundStart + RoundEvent、落起始日志。
void startRound(const agent::infra::AgentContext& ctx, std::string* err) {
    using agent::storage::product::bridge::StorageEventSink;
    // sink 初始化(惰性)
    StorageEventSink::instance().init(err);

    // 重置 chunk 累加
    auto& st = emitState();
    st = ChunkEmitState{};
    st.t0_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();

    // 1. 发布 RoundStart + RoundEvent(begin=true)
    {
        AgentEvent e;
        e.kind = AgentEventKind::RoundStart;
        e.ctx = ctx;
        busOf(ctx).publish(e);

        AgentEvent re;
        re.kind = AgentEventKind::RoundEvent;
        re.ctx = ctx;
        re.round_no = ctx.round_id;
        re.begin = true;
        re.max_rounds = ctx.max_rounds > 0 ? ctx.max_rounds : agent::infra::kDefaultMaxRounds;
        busOf(ctx).publish(re);
    }

    // 1b. 落库:轮次起始日志(oplogs)；roundlist 行由 RoundPersister 在轮末统一落(避免双写)
    {
        const int max_rounds = ctx.max_rounds > 0 ? ctx.max_rounds
                                                  : agent::infra::kDefaultMaxRounds;
        sinkLog(ctx, "--- 执行轮次 " + std::to_string(ctx.round_id) + "/" +
                         std::to_string(max_rounds) + " ---");
    }
}

// 组装本轮请求:工具清单 + Prompt.build + 压缩前的原始输入上下文。
void buildRequest(const agent::infra::AgentContext& ctx,
                  const std::vector<agent::infra::Message>& messages_in, RoundState* state,
                  std::string* err) {
    // 2. 组装请求
    // 🔴 工具集只认本会话已装配的那份（ToolsManager 内部按 allowed_tools 过滤过）：
    //    这里**不再退回未过滤的 builtin 基线** —— 那会绕过角色白名单。
    std::string terr;
    std::vector<agent::infra::ToolDef> tools =
        agent::infra::Infra::instance().tools().listAll(ctx, &terr);
    if (!terr.empty()) {
        sinkLog(ctx, "[工具集] 本会话工具集不可用（" + terr + "）⇒ 本轮不下发任何工具", "warn");
    }

    state->req = promptOf(ctx).build(ctx, messages_in, tools,
                                     ctx.prompt_overrides,
                                     ctx.title_prompt_override);

    // 2a. 🔴 **请求体净化**（2026-10-30 MiMo 真 LLM 取证后新增，根因防线）。
    //     服务端会把原生 tool_calls 的 arguments 流**截断**（实测在长字符串参数值处停发）
    //     ⇒ 参数不是合法 JSON ⇒ 服务端回 400「Invalid request parameters」
    //     ⇒ 而 400 被判「永久拒绝」⇒ 零重试 ⇒ 整个子 Agent / 整条消息直接废掉。
    //     这里在**发出前**把历史里参数非法的 tool_call 剥掉（tool 结果消息保留）：
    //     服务端就不会再因坏参数拒绝，模型看到工具结果后自己重新规划。
    //     🔴 必须是「剥掉」而不是「修好」：非法参数在本地已不可信（无法还原真值）。
    {
        const int stripped = agent::infra::Infra::instance().llm().stripInvalidToolCalls(
            &state->req.messages);
        if (stripped > 0) {
            sinkLog(ctx, "[请求体净化] 剥掉 " + std::to_string(stripped) +
                         " 个参数非法的 tool_call（避免服务端 400）", "warn");
        }
    }

    // 2b. 原始输入上下文（落 roundlist.usermsg）——**必须在压缩之前算**(压缩会改写 req.messages)。
    state->raw_ctx_text = agent::infra::Infra::instance().prompt().buildContextText(state->req.messages);

    // req.messages 的前缀是构建期消息（system 等），历史从 [prefix] 开始 ——
    // 压缩会**删掉整轮**（被摘要替代）⇒ 前缀长度必须在压缩**之前**算出来。
    state->hist_prefix = state->req.messages.size() >= messages_in.size()
                             ? state->req.messages.size() - messages_in.size() : 0;
}

// 内部机制闸门（上下文压缩）：预计上下文占用超阈值才压；机制本体在 internal/compress，
// 这里只做触发 + 通知界面。🔴 判据用「预计上下文占用」= 上一轮**真实**占用 + 本轮新增估算
// (与日志页占用率同源)；只用消息估算会低估 6~7 倍 ⇒ 永远不触发。
void applyCompress(const agent::infra::AgentContext& ctx, RoundState* state,
                   long long last_prompt_tokens, long long last_completion_tokens,
                   long long last_msg_tokens) {
    const long long est_context = agent::internal::compress::predictedContextTokens(
        state->req, last_prompt_tokens, last_completion_tokens, last_msg_tokens);
    const agent::internal::compress::Notify notify =
        [&ctx](bool compressing) { publishCompressEvent(ctx, compressing); };
    const auto comp = agent::internal::compress::run(ctx, state->req, est_context, notify);
    // 🔴 压缩失败 ⇒ 内部 LLM 的 4xx/5xx/超时**只留在 compress.log 文件里**，
    //    oplogs 里查不到 ⇒ 这里补一条 error 级（压缩失败**不中断**本轮，原文照发）。
    if (!comp.error.empty()) {
        agent::product::support::logError(ctx, "compress.llm",
                                          "上下文压缩失败：" + comp.error, false);
    }
    if (!comp.compressed) return;
    // 校验不过 ⇒ 不应用压缩（原文照发），只写日志（这不是本轮失败）。
    if (!agent::internal::compress::verifyCompressedStream(state->req.messages, comp.messages)) {
        sinkLog(ctx, "[compress] 压缩结果未通过落地校验（无摘要块 / 最新一轮被压 / 未变短）"
                     " ⇒ 本轮按未压缩发送");
        return;
    }
    state->req.messages = comp.messages;
    state->compressed_ctx = comp.compressed_ctx;
    state->compressed_messages = comp.messages;
    state->comp_result = comp;
}

// 流式调用 LLM:逐 chunk 累积素材,边收边 publish。
void streamRound(const agent::infra::AgentContext& ctx, RoundState* state, std::string* err) {
    state->llm_t0 = std::chrono::steady_clock::now();
    state->llm_t0_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           state->llm_t0.time_since_epoch()).count();
    // 每轮重发前清掉中断标志（上一轮 think 超时置过位）。
    if (ctx.stream_abort) ctx.stream_abort->store(false);
    agent::infra::Infra::instance().llm().streamChat(
        ctx, state->req,
        [&](const agent::infra::LlmChunk& c) { applyChunk(ctx, c, state); },
        err);
    // 🔴 「思考超长」⇒ 本轮是被**我们自己**掐断的（不是服务端失败）：错误文案要说清超时情况。
    if (state->think_timeout) {
        *err = "思考超时（持续 " + std::to_string(ctx.think_timeout_ms / 60000) +
               " 分钟只有思维链、没有正文也没有工具调用）⇒ 已中断本轮";
        return;
    }
    // 🔴 被取消 ⇒ 本轮是「用户主动中断」，不是失败。applyChunk 里每 chunk 查过一次；
    //    但「取消发生在两次 chunk 之间」时走不到那里 ⇒ 这里兜底
    //    （否则收口报 failed ⇒ 前端把用户的取消显示成失败）。
    //    判据用 cancelRequested（不用 stream_abort：后者也会被「思考超长」置位）。
    if (!state->stopped_by_cancel) {
        auto* sess = Agent::instance().getSession(ctx.session_id);
        if (sess && sess->cancelRequested()) state->stopped_by_cancel = true;
    }
}

// 重发前清掉上一次尝试攒下的东西:正文/思考/工具分片/用量。
// 🔴 请求(req)与压缩结果**不动** —— 重试是「同一个请求再发一次」，
//    不重跑压缩、不换轮号 ⇒ 压缩日志/轮号/落库行数都不受影响。
void resetStreamAcc(RoundState* state) {
    state->assistant_text.clear();
    state->assistant_think.clear();
    state->tool_calls.clear();
    state->usage = roundusage::UsageAcc();
    // 🔴 「思考超长」的判定状态也要清：重试是**新的一次尝试**，不能沿用上一次的超时结论
    //    （不清 ⇒ 第二次 attempt 的第一片思考就被判超时，直接进死循环）。
    state->think_timeout = false;
    state->think_only_since_ms = 0;
}

// 正文协议兜底 + 剥离 + 补 tool_call id。
void normalizeToolCalls(const agent::infra::AgentContext& ctx, RoundState* state) {
    // 🔴 **先留一份正文原文**：3c 会把协议文本（XML/JSON）从正文里**剥掉**，
    //    而 3e 的参数兜底恰恰要读那份原文（服务端截断原生参数时，正文里那份是完整的）。
    //    顺序颠倒 ⇒ 兜底永远读到已被剥空的正文 ⇒ 等于没有兜底。
    const std::string raw_text = state->assistant_text;
    // 3c. 正文协议兜底 + 剥离:原生 tool_calls 为空 ⇒ 从正文解析出工具调用执行;协议文本
    //     (XML / JSON)**无条件**剥掉(旧守卫是「tool_calls 为空才剥」⇒ 模型同时给原生调用
    //     和正文 JSON 时，JSON 原样漏进气泡与正文列)。
    if (!state->assistant_text.empty()) {
        if (state->tool_calls.empty()) {
            auto parsed = agent::infra::Infra::instance().llm()
                              .parseTextToolCalls(ctx, state->assistant_text);
            if (!parsed.empty()) state->tool_calls = std::move(parsed);
        }
        state->assistant_text = agent::infra::Infra::instance().llm()
                                    .stripTextToolCalls(ctx, state->assistant_text);
    }

    // 3d. 补 tool_call id:原生调用可能**没有 id**(空 id 回传 ⇒ 服务端 "duplicate tool_call id"
    //     报错、HTTP 400 ⇒ 第 2 轮被拒)⇒ 按序号补一个稳定 id(三处共用同一个)。
    for (size_t i = 0; i < state->tool_calls.size(); ++i) {
        if (state->tool_calls[i].id.empty()) {
            state->tool_calls[i].id = "call_" + std::to_string(i + 1);
        }
    }

    // 3e. 🔴 **回喂前校验并修复工具参数**（2026-10-30 MiMo 真 LLM 取证后新增）。
    //     服务端会把原生 tool_calls 的 arguments 流**截断**（实测在长字符串参数值处停发），
    //     本地不校验就回喂 ⇒ 服务端 400「Invalid request parameters」⇒ 整个子 Agent 直接废掉。
    //     修复顺序：原生合法 → 用正文协议那份（完整）兜底 → 置空参 `{}`。
    const auto rep = agent::infra::Infra::instance().llm()
                         .repairToolCallArgs(ctx, &state->tool_calls, raw_text);
    if (rep.repaired > 0) {
        sinkLog(ctx, "[工具参数修复] 本轮 " + std::to_string(rep.repaired) +
                         " 个工具调用参数被服务端截断 ⇒ 已修复（正文兜底 " +
                         std::to_string(rep.from_text) + " 个 / 置空参数 " +
                         std::to_string(rep.to_empty) + " 个）", "warn");
    }
}

}  // namespace rounddetail
}  // namespace agent::product
