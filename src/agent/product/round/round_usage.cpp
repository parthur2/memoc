// product/round/round_usage.cpp —— 轮次 token 用量统计与明细 JSON 的实现。
// 口径真源 = doc/product/official/app/round_usage.md。
#include "product/round/round_usage.h"

#include "support/json_mini.h"
#include "support/text_util.h"

namespace agent::product::roundusage {

void UsageAcc::onUsage(const agent::infra::LlmUsage& u) {
    if (!u.valid) return;
    reported = true;
    prompt = u.prompt_tokens;
    completion = u.completion_tokens;
    total = u.total_tokens > 0 ? u.total_tokens : (u.prompt_tokens + u.completion_tokens);
    cached = u.cached_tokens;
}

void UsageAcc::fallbackByText(const std::string& text) {
    if (reported) return;
    completion = (long long)memoc::util::estimateTokensFromChars(text);
    total = completion;
}

std::string dumpToolCallsJson(const std::vector<agent::infra::ToolCall>& calls) {
    json_mini::Value arr = json_mini::Value::makeArray();
    for (const auto& tc : calls) {
        json_mini::Value o = json_mini::Value::makeObject();
        o.obj["id"] = json_mini::Value::makeString(tc.id);
        o.obj["name"] = json_mini::Value::makeString(tc.name);
        json_mini::Value input = json_mini::Value::makeString(tc.arguments_json);
        try {
            json_mini::Value parsed = json_mini::parse(tc.arguments_json.empty() ? "{}"
                                                                                 : tc.arguments_json);
            if (parsed.isObject()) input = std::move(parsed);
        } catch (...) {
        }
        o.obj["input"] = std::move(input);
        o.obj["ok"] = json_mini::Value::makeBool(tc.ok);
        o.obj["error"] = json_mini::Value::makeString(tc.error);
        o.obj["duration_ms"] = json_mini::Value::makeNumber((double)tc.duration_ms);
        o.obj["output"] = json_mini::Value::makeString(tc.result);
        arr.arr.push_back(std::move(o));
    }
    return json_mini::dump(arr);
}

namespace {

// 工具占用量估算：入参(模型**输出**侧) 与 结果(回灌给模型的**输入**侧) 分开算。
// 服务端 usage 不单列工具 token（工具结果混在下一轮的 prompt_tokens 里），
// 这里按字符本地估算，给 usage JSON 一个可解释的「工具占用量」。
struct ToolTokenStat {
    long long call_tokens   = 0;   // 工具入参（模型生成的参数）
    long long result_tokens = 0;   // 工具结果（回灌给模型的正文）
    long long total() const { return call_tokens + result_tokens; }
};

// 工具结果回灌给模型的内容口径：失败时是 "错误: " + 原因（与信封开关关掉时的旧行为一致）。
std::string toolResultContent(const agent::infra::ToolCall& tc) {
    return tc.ok ? tc.result : ("错误: " + tc.error);
}

ToolTokenStat calcToolTokens(const std::vector<agent::infra::ToolCall>& calls) {
    ToolTokenStat st;
    for (const auto& tc : calls) {
        st.call_tokens +=
            (long long)memoc::util::estimateTokensFromChars(tc.arguments_json);
        st.result_tokens +=
            (long long)memoc::util::estimateTokensFromChars(toolResultContent(tc));
    }
    return st;
}

// compress 段：字节口径 + 两个百分比（都相对「压缩前的完整上下文」）。
json_mini::Value buildCompressStats(long long ctx_bytes, long long material_bytes,
                                     long long summary_bytes, int targets) {
    const double denom = ctx_bytes > 0 ? (double)ctx_bytes : 0.0;
    json_mini::Value cp = json_mini::Value::makeObject();
    cp.obj["ctx_bytes"]      = json_mini::Value::makeNumber((double)ctx_bytes);
    cp.obj["material_bytes"] = json_mini::Value::makeNumber((double)material_bytes);
    cp.obj["summary_bytes"]  = json_mini::Value::makeNumber((double)summary_bytes);
    cp.obj["material_pct"]   = json_mini::Value::makeNumber(denom > 0 ? material_bytes * 100.0 / denom : 0.0);
    cp.obj["summary_pct"]    = json_mini::Value::makeNumber(denom > 0 ? summary_bytes * 100.0 / denom : 0.0);
    cp.obj["targets"]        = json_mini::Value::makeNumber((double)targets);
    return cp;
}

}  // namespace

std::string buildUsageJson(const agent::infra::AgentContext& ctx,
                            const UsageAcc& usage,
                            const std::string& user_msg,
                            const std::vector<agent::infra::ToolCall>& calls,
                            long long latency_ms, long long ttft_ms, long long decode_ms) {
    const ToolTokenStat tool = calcToolTokens(calls);
    const long long user_tokens = (long long)memoc::util::estimateTokensFromChars(user_msg);
    const long long actual_input  = usage.prompt;
    const long long actual_output = usage.completion;

    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["v"]      = json_mini::Value::makeNumber(1);
    o.obj["source"] = json_mini::Value::makeString(usage.reported ? "provider" : "estimate");
    o.obj["prompt_tokens"]     = json_mini::Value::makeNumber((double)actual_input);
    o.obj["completion_tokens"] = json_mini::Value::makeNumber((double)actual_output);
    o.obj["total_tokens"]      = json_mini::Value::makeNumber((double)usage.total);
    o.obj["cached_tokens"]     = json_mini::Value::makeNumber((double)usage.cached);
    o.obj["user_tokens"]       = json_mini::Value::makeNumber((double)user_tokens);
    o.obj["tool_tokens"]       = json_mini::Value::makeNumber((double)tool.total());
    o.obj["tool_call_tokens"]  = json_mini::Value::makeNumber((double)tool.call_tokens);
    o.obj["tool_result_tokens"]= json_mini::Value::makeNumber((double)tool.result_tokens);

    const long long ctx_win = ctx.llm.context_window;
    const long long max_out = ctx.llm.max_output;
    json_mini::Value limits = json_mini::Value::makeObject();
    limits.obj["context"] = json_mini::Value::makeNumber((double)ctx_win);
    limits.obj["input"]   = json_mini::Value::makeNumber((double)(ctx_win > max_out ? ctx_win - max_out : 0));
    limits.obj["output"]  = json_mini::Value::makeNumber((double)max_out);
    o.obj["limits"] = std::move(limits);

    json_mini::Value actual = json_mini::Value::makeObject();
    actual.obj["context"] = json_mini::Value::makeNumber((double)(actual_input + actual_output));
    actual.obj["input"]   = json_mini::Value::makeNumber((double)actual_input);
    actual.obj["output"]  = json_mini::Value::makeNumber((double)actual_output);
    o.obj["actual"] = std::move(actual);

    o.obj["ttft_ms"]    = json_mini::Value::makeNumber((double)ttft_ms);
    o.obj["latency_ms"] = json_mini::Value::makeNumber((double)latency_ms);
    o.obj["decode_ms"]  = json_mini::Value::makeNumber((double)decode_ms);

    json_mini::Value est = json_mini::Value::makeArray();
    for (const char* f : {"user_tokens", "tool_tokens", "tool_call_tokens", "tool_result_tokens"})
        est.arr.push_back(json_mini::Value::makeString(f));
    o.obj["est_fields"] = std::move(est);
    return json_mini::dump(o);
}

// 压缩标签行的 usage JSON：与普通轮同结构 + compress 统计段（字节口径）。
std::string buildCompressUsageJson(const agent::infra::AgentContext& ctx,
                                   const UsageAcc& usage,
                                   long long latency_ms,
                                   long long ctx_bytes,
                                   long long material_bytes,
                                   long long summary_bytes,
                                   int targets) {
    const long long actual_input  = usage.prompt;
    const long long actual_output = usage.completion;

    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["v"]      = json_mini::Value::makeNumber(1);
    o.obj["source"] = json_mini::Value::makeString(usage.reported ? "provider" : "estimate");
    o.obj["prompt_tokens"]     = json_mini::Value::makeNumber((double)actual_input);
    o.obj["completion_tokens"] = json_mini::Value::makeNumber((double)actual_output);
    o.obj["total_tokens"]      = json_mini::Value::makeNumber((double)usage.total);
    o.obj["cached_tokens"]     = json_mini::Value::makeNumber((double)usage.cached);

    const long long ctx_win = ctx.llm.context_window;
    const long long max_out = ctx.llm.max_output;
    json_mini::Value limits = json_mini::Value::makeObject();
    limits.obj["context"] = json_mini::Value::makeNumber((double)ctx_win);
    limits.obj["input"]   = json_mini::Value::makeNumber((double)(ctx_win > max_out ? ctx_win - max_out : 0));
    limits.obj["output"]  = json_mini::Value::makeNumber((double)max_out);
    o.obj["limits"] = std::move(limits);

    json_mini::Value actual = json_mini::Value::makeObject();
    actual.obj["context"] = json_mini::Value::makeNumber((double)(actual_input + actual_output));
    actual.obj["input"]   = json_mini::Value::makeNumber((double)actual_input);
    actual.obj["output"]  = json_mini::Value::makeNumber((double)actual_output);
    o.obj["actual"] = std::move(actual);

    o.obj["ttft_ms"]    = json_mini::Value::makeNumber(0);
    o.obj["latency_ms"] = json_mini::Value::makeNumber((double)latency_ms);
    o.obj["decode_ms"]  = json_mini::Value::makeNumber(0);

    // compress 段：字节口径 + 两个百分比（都相对「压缩前的完整上下文」）。
    o.obj["compress"] = buildCompressStats(ctx_bytes, material_bytes, summary_bytes, targets);

    json_mini::Value est = json_mini::Value::makeArray();
    o.obj["est_fields"] = std::move(est);
    return json_mini::dump(o);
}

std::string lastUserMsg(const std::vector<agent::infra::Message>& messages) {
    for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
        if (it->role == agent::infra::MessageRole::User) return it->content;
    }
    return "";
}

}  // namespace agent::product::roundusage
