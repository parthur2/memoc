// infra/stream/stream_manager.cpp —— StreamManager 实现(OpenAI SSE chunk 解析)
#include "infra/stream/stream_manager.h"

#include "support/include/support/json_mini.h"

namespace agent::infra {

namespace {

constexpr std::string_view kSsePrefix = "data: ";

// 从 delta 里抽 tool_call 的 index / id / name / arguments 分片
void appendToolCallDelta(const json_mini::Value& tc, LlmChunk& c) {
    if (!tc.isObject()) return;
    if (const auto* idx = tc.get("index")) {
        if (idx->type == json_mini::Value::Number) c.tool_call.index = (int)idx->num;
    }
    if (const auto* id = tc.get("id")) {
        if (id->type == json_mini::Value::String) c.tool_call.id = id->str;
    }
    if (const auto* fn = tc.get("function")) {
        if (const auto* nm = fn->get("name")) {
            if (nm->type == json_mini::Value::String) c.tool_call.name = nm->str;
        }
        if (const auto* av = fn->get("arguments")) {
            if (av->type == json_mini::Value::String) c.tool_call.arguments_json += av->str;
        }
    }
}

// 从 SSE 段的 usage 字段取 token 消耗;没有 → 不产出 chunk。
void appendUsageChunk(const json_mini::Value& root, std::vector<LlmChunk>& out) {
    const auto* usage = root.get("usage");
    if (!usage || !usage->isObject()) return;
    LlmChunk c;
    c.kind = LlmChunk::Kind::Usage;
    c.usage.valid = true;
    if (const auto* v = usage->get("prompt_tokens"))
        c.usage.prompt_tokens = (long long)v->asNumber(0);
    if (const auto* v = usage->get("completion_tokens"))
        c.usage.completion_tokens = (long long)v->asNumber(0);
    if (const auto* v = usage->get("total_tokens"))
        c.usage.total_tokens = (long long)v->asNumber(0);
    // 缓存命中 token(OpenAI 兼容形态: prompt_tokens_details.cached_tokens)。
    // 没有这层 ⇒ cached=0(「服务端没报」,不是「一定没命中」)。
    if (const auto* det = usage->get("prompt_tokens_details")) {
        if (const auto* v = det->get("cached_tokens"))
            c.usage.cached_tokens = (long long)v->asNumber(0);
    }
    out.push_back(std::move(c));
}

// 从 SSE 段的 error 字段抽错误文案 → 产一个 Kind::Error chunk。
// 🔴 必须有：OpenAI 兼容服务端在**流式请求里**报错时 HTTP 状态码**仍是 200**，错误写在 SSE 第一段里。
// 🔴 服务端错误文案三种形态都要认：{"error":{...}} / {"error":"..."} / {"object":"error",...}。
void appendErrorChunk(const json_mini::Value& root, std::vector<LlmChunk>& out) {
    std::string msg;
    const auto* err = root.get("error");
    if (err) {
        if (err->type == json_mini::Value::String) {
            msg = err->str;
        } else if (err->isObject()) {
            if (const auto* m = err->get("message")) {
                msg = m->asString("");
            }
            if (msg.empty()) {
                if (const auto* t = err->get("type")) msg = t->asString("");
            }
            if (msg.empty()) {
                if (const auto* c = err->get("code")) msg = c->asString("");
            }
        }
    }
    // ③ 顶层形态：{"object":"error","message":"..."}
    if (msg.empty()) {
        if (const auto* obj = root.get("object")) {
            if (obj->asString("") == "error") {
                if (const auto* m = root.get("message")) msg = m->asString("");
            }
        }
    }
    if (msg.empty()) return;
    LlmChunk c;
    c.kind = LlmChunk::Kind::Error;
    c.error_msg = msg;
    out.push_back(std::move(c));
}

// 剥掉 SSE 的 "data: " 前缀（没有前缀就原样返回）。
std::string_view stripSsePrefix(std::string_view raw) {
    if (raw.size() >= kSsePrefix.size() &&
        raw.substr(0, kSsePrefix.size()) == kSsePrefix) {
        return raw.substr(kSsePrefix.size());
    }
    return raw;
}

// delta → 文本 / 思考 / 工具调用三类 chunk。
void appendDeltaChunks(const json_mini::Value& delta, std::vector<LlmChunk>& out) {
    if (const auto* cv = delta.get("content")) {
        std::string text = cv->asString("");
        if (!text.empty()) {
            LlmChunk c;
            c.kind = LlmChunk::Kind::TextDelta;
            c.text = std::move(text);
            out.push_back(std::move(c));
        }
    }
    if (const auto* rv = delta.get("reasoning_content")) {
        if (rv->type == json_mini::Value::String && !rv->str.empty()) {
            LlmChunk c;
            c.kind = LlmChunk::Kind::ReasoningDelta;
            c.text = rv->str;
            out.push_back(std::move(c));
        }
    }
    if (const auto* tcs = delta.get("tool_calls")) {
        if (!tcs->isArray()) return;
        for (const auto& tc : tcs->arr) {
            LlmChunk c;
            c.kind = LlmChunk::Kind::ToolCallDelta;
            appendToolCallDelta(tc, c);
            out.push_back(std::move(c));
        }
    }
}

}  // namespace

StreamManager& StreamManager::instance() {
    static StreamManager s;
    return s;
}

void StreamManager::parseChunks(const AgentContext&, std::string_view raw,
                                std::vector<LlmChunk>& out) {
    if (raw.empty()) return;
    std::string_view json = stripSsePrefix(raw);
    if (json.empty()) return;
    if (json == "[DONE]") {
        LlmChunk done;
        done.kind = LlmChunk::Kind::Done;
        out.push_back(std::move(done));
        return;
    }
    json_mini::Value root;
    try { root = json_mini::parse(std::string(json)); }
    catch (...) { return; }
    if (!root.isObject()) return;
    // 🔴 usage 段(带 include_usage 时流末尾会多这一段)choices 是**空数组**,
    //    必须先摘 usage 再判 choices,否则 token 消耗整段被丢掉。
    appendUsageChunk(root, out);
    // 🔴 错误段必须**在 choices 之前**判：服务端报错的流里 choices 根本不存在，
    //    判晚了就当普通段丢掉 ⇒ 这一轮看起来像「模型什么都没干」。
    appendErrorChunk(root, out);
    const auto* choices = root.get("choices");
    if (!choices || !choices->isArray() || choices->arr.empty()) return;
    const auto& ch0 = choices->arr[0];
    const auto* delta = ch0.get("delta");
    if (!delta || !delta->isObject()) return;
    appendDeltaChunks(*delta, out);
}

LlmChunk StreamManager::parseChunk(const AgentContext& ctx, std::string_view raw_chunk) {
    std::vector<LlmChunk> chunks;
    parseChunks(ctx, raw_chunk, chunks);
    return chunks.empty() ? LlmChunk{} : chunks.front();
}

std::string StreamManager::accumulateToolArgs(const AgentContext&,
                                               const std::string& current,
                                               std::string_view delta) {
    return current + std::string(delta);
}

bool StreamManager::isStreamDone(std::string_view raw) {
    if (raw.size() >= kSsePrefix.size() &&
        raw.substr(0, kSsePrefix.size()) == kSsePrefix) {
        return raw.substr(kSsePrefix.size()) == "[DONE]";
    }
    return raw == "[DONE]";
}

}  // namespace agent::infra
