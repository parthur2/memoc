// infra/llm/llm_manager.cpp —— LlmManager 真实 OpenAI 协议实现
// Phase 8: LLM 配置走 ctx.llm(per-session 可覆盖);env 仅作 fallback。
// Phase 10: 按 ctx.log_paths 路由 7 个 LLM 日志文件(llm_trace/llm_request/llm_response/llm_content/llm_msg/...)。
#include "infra/llm/llm_manager.h"

#include "infra/http/http_manager.h"
#include "infra/infra.h"
#include "infra/llm/llm_error_cause.h"
#include "infra/llm/llm_error_classify.h"
#include "infra/llm/llm_error_policy.h"
#include "infra/llm/llm_log.h"
#include "infra/llm/model_profile/model_profile.h"
#include "infra/llm/tool_envelope.h"
#include "infra/llm/tool_text.h"

#include "storage/product/bridge/config_provider.h"

#include <chrono>
#include <sstream>
#include <unordered_map>

namespace agent::infra {

using llm_detail::jsonEscape;

LlmManager& LlmManager::instance() {
    static LlmManager s;
    return s;
}

namespace {

// 解析最终 LLM 配置:ctx.llm > ConfigProvider > env > 默认值。
struct Resolved {
    std::string model;
    std::string base_url;
    std::string endpoint_path;
    std::string api_key;
    std::string api_type;
    bool        support_vision = false;
};
Resolved resolveLlm(const AgentContext& ctx) {
    using agent::storage::product::bridge::ConfigProvider;
    Resolved r;
    // 优先 ctx.llm
    r.model     = ctx.llm.model;
    r.base_url  = ctx.llm.base_url;
    r.endpoint_path = ctx.llm.endpoint_path;
    r.api_key   = ctx.llm.api_key;
    r.api_type  = ctx.llm.api_type;
    r.support_vision = ctx.llm.support_vision;
    // 第 2 条路径:ConfigProvider(bootstrap 期注入的 registry.db provider 值)
    auto& cp = ConfigProvider::instance();
    if (r.base_url.empty()) r.base_url = cp.getStr("llm", "base_url", "");
    if (r.api_key.empty())  r.api_key  = cp.getStr("llm", "api_key", "");
    if (r.model.empty())    r.model    = cp.getStr("llm", "default_model", "");
    if (r.api_type.empty()) r.api_type = cp.getStr("llm", "api_type", "openai_chat");
    // 第 3 条路径:env
    if (r.base_url.empty()) {
        const char* e = std::getenv("LLM_BASE_URL");
        if (e && *e) r.base_url = e;
    }
    if (r.base_url.empty()) r.base_url = "https://api.openai.com/v1";
    if (r.api_key.empty()) {
        const char* e = std::getenv("LLM_API_KEY");
        if (e && *e) r.api_key = e;
    }
    if (r.model.empty()) {
        const char* e = std::getenv("LLM_MODEL");
        if (e && *e) r.model = e;
    }
    if (r.api_type.empty()) r.api_type = "openai_chat";
    return r;
}

// 从一条 SSE 行里抽 meta（model / finish_reason / usage），供 response_meta 用。
// line: 原始 SSE 行（可带 "data: " 前缀）；model/finishReason: 出参（累积）；
// promptTokens/completionTokens/totalTokens: usage 出参（-1 = 没拿到）。
void accumulateMeta(const std::string& line, std::string& model, std::string& finishReason,
                     long long& promptTokens, long long& completionTokens,
                     long long& totalTokens) {
    std::string_view j = line;
    const std::string kData = "data: ";
    if (j.rfind(kData, 0) == 0) j = j.substr(kData.size());
    if (j.empty() || j == "[DONE]") return;
    json_mini::Value root;
    try { root = json_mini::parse(std::string(j)); }
    catch (...) { return; }
    if (!root.isObject()) return;
    if (const auto* mv = root.get("model")) {
        const std::string s = mv->asString("");
        if (!s.empty()) model = s;
    }
    if (const auto* usage = root.get("usage")) {
        if (usage->isObject()) {
            if (const auto* v = usage->get("prompt_tokens"))
                promptTokens = (long long)v->asNumber(0);
            if (const auto* v = usage->get("completion_tokens"))
                completionTokens = (long long)v->asNumber(0);
            if (const auto* v = usage->get("total_tokens"))
                totalTokens = (long long)v->asNumber(0);
        }
    }
    const json_mini::Value* choices = root.get("choices");
    if (choices && choices->isArray()) {
        const json_mini::Value* c0 = choices->at(0);
        if (c0) {
            if (const auto* fr = c0->get("finish_reason")) {
                const std::string s = fr->asString("");
                if (!s.empty()) finishReason = s;
            }
        }
    }
}

// 原生 tool_call → 日志用的 XML 文本（格式同旧架构 renderNativeToolCallsXml）。
// tc: 工具调用（name / arguments_json）。
std::string renderToolCallXml(const ToolCall& tc) {
    if (tc.name.empty()) return "";
    std::string out = "<function=" + tc.name + ">\n";
    json_mini::Value args;
    bool okJson = true;
    try { args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json); }
    catch (...) { okJson = false; }
    if (!okJson || !args.isObject()) {
        if (!tc.arguments_json.empty())
            out += "<parameter=raw>" + tc.arguments_json + "</parameter>\n";
    } else {
        for (const auto& kv : args.obj) {
            const json_mini::Value& val = kv.second;
            const std::string v = (val.type == json_mini::Value::String) ? val.str
                                                                        : json_mini::dump(val);
            out += "<parameter=" + kv.first + ">" + v + "</parameter>\n";
        }
    }
    out += "</function>";
    return out;
}

// 角色枚举 → 协议里的 role 字符串。
const char* roleName(MessageRole r) {
    switch (r) {
        case MessageRole::System:    return "system";
        case MessageRole::User:      return "user";
        case MessageRole::Assistant: return "assistant";
        case MessageRole::Tool:      return "tool";
    }
    return "user";
}

// 一条消息 → JSON 片段（role / content / tool_call_id / tool_calls）。
// assistant 消息带工具调用时必须原样回传，否则 tool 结果找不到对应的 tool_call.id。
// 🔴 带图（image_urls 非空）时 content 换成 OpenAI 多模态分片数组：[{type:text},{type:image_url}]。
void appendMessageJson(std::ostringstream& body, const Message& m) {
    if (!m.image_urls.empty()) {
        body << "{\"role\":\"" << roleName(m.role) << "\",\"content\":[{\"type\":\"text\",\"text\":\""
             << jsonEscape(m.content) << "\"}";
        for (const std::string& u : m.image_urls) {
            body << ",{\"type\":\"image_url\",\"image_url\":{\"url\":\"" << jsonEscape(u) << "\"}}";
        }
        body << "]}";
    } else {
        body << "{\"role\":\"" << roleName(m.role) << "\",\"content\":\""
             << jsonEscape(m.content) << "\"";
    }
    if (!m.tool_call_id.empty()) {
        body << ",\"tool_call_id\":\"" << jsonEscape(m.tool_call_id) << "\"";
    }
    if (!m.tool_calls.empty()) {
        body << ",\"tool_calls\":[";
        for (size_t t = 0; t < m.tool_calls.size(); ++t) {
            if (t > 0) body << ",";
            body << "{\"id\":\"" << jsonEscape(m.tool_calls[t].id) << "\",\"type\":\"function\","
                 << "\"function\":{\"name\":\"" << jsonEscape(m.tool_calls[t].name) << "\","
                 << "\"arguments\":\"" << jsonEscape(m.tool_calls[t].arguments_json) << "\"}}";
        }
        body << "]";
    }
    body << "}";
}

// 工具定义数组 → JSON 片段。
void appendToolsJson(std::ostringstream& body, const std::vector<ToolDef>& tools) {
    if (tools.empty()) return;
    body << ",\"tools\":[";
    for (size_t i = 0; i < tools.size(); ++i) {
        if (i > 0) body << ",";
        body << "{\"type\":\"function\",\"function\":{"
             << "\"name\":\"" << jsonEscape(tools[i].name) << "\""
             << ",\"description\":\"" << jsonEscape(tools[i].description) << "\""
             << ",\"parameters\":" << tools[i].parameters_json
             << "}}";
    }
    body << "]";
}

// 构造请求体（model / messages / tools / temperature / max_tokens）。
// req: 请求结构；model: 实际发送的模型名。
std::string buildRequestBody(const Request& req, const std::string& model) {
    std::ostringstream body;
    body << "{\"model\":\"" << jsonEscape(model) << "\",\"stream\":true,\"messages\":[";
    for (size_t i = 0; i < req.messages.size(); ++i) {
        if (i > 0) body << ",";
        appendMessageJson(body, req.messages[i]);
    }
    body << "]";
    // 按模型档案决定是否下发原生 tools 数组（档案里 native_tools=false 的模型只走正文协议）。
    if (llm::modelProfileFor(model).native_tools) appendToolsJson(body, req.tools);
    if (req.temperature > 0) body << ",\"temperature\":" << req.temperature;
    if (req.max_tokens > 0) body << ",\"max_tokens\":" << req.max_tokens;
    // 🔴 jinja 模板变量原样透传（llama.cpp / vLLM 都认 chat_template_kwargs）。
    //    用途 = 对 reasoning 模型控制思考强度（{"enable_thinking":false} 跳过思考）。
    //    没配 ⇒ 不下发 ⇒ 服务端默认行为不变。
    if (!req.chat_template_kwargs.empty()) {
        body << ",\"chat_template_kwargs\":" << req.chat_template_kwargs;
    }
    // 🔴 必须显式要 usage:流式响应默认**不返回** token 消耗,
    //    不带这一段 ⇒ roundlist/messagelist 的 usage_tokens 永远是 0。
    body << ",\"stream_options\":{\"include_usage\":true}";
    body << "}";
    return body.str();
}

// 一次请求的流式累积器（llm_trace / llm_content / llm_response 的素材）。
struct StreamAcc {
    std::string raw, content, think, toolcalls;   // SSE 原文 / 正文 / 思考 / 工具调用
    std::string metaModel, metaFinish;             // 服务端回传的模型名 / 结束原因
    long long metaPrompt = -1, metaCompletion = -1, metaTotal = -1;  // usage
    long long firstTokenMs = -1;                   // 首 token 耗时（-1 = 没等到）
    int index = 0;                                // llm_response 事件序号
    // 🔴 服务端在**流里**报的错（HTTP 仍是 200，错误写在 SSE 段里）。
    //    没有它 ⇒ 这一轮 content/tool_calls 全空 ⇒ 看起来像「模型什么都没干」。
    std::string errMsg;
    std::chrono::steady_clock::time_point t0;     // 起始时刻
};

// 服务端在**最后一段 choices** 里给结束原因（finish_reason），那段的 delta 是空的
// ⇒ parseChunks 产不出任何 chunk ⇒ 这个信息以前在回调里**整个丢失**
// ⇒ 补一个带 finish_reason 的 Done chunk（Done 不发业务事件，不影响对话链路）。
void appendFinishReasonChunk(std::vector<LlmChunk>* chunks, const std::string& finish_reason) {
    if (finish_reason.empty()) return;
    LlmChunk done;
    done.kind = LlmChunk::Kind::Done;
    done.finish_reason = finish_reason;
    chunks->push_back(std::move(done));
}

// 处理一条 SSE 行：累积素材 + 写 llm_response 事件 + 解析出 chunk 回调。
// ctx: 会话上下文；line: 原始 SSE 行；acc: 累积器；cb: chunk 回调。
void handleStreamLine(const AgentContext& ctx, std::string_view line, StreamAcc& acc,
                      const LlmManager::StreamCallback& cb) {
    const long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - acc.t0).count();
    if (!line.empty()) {
        acc.raw += line;
        acc.raw += "\n";
        llm_log::appendResponseEvent(ctx, (int)ctx.round_id, acc.index++, "other",
                                     std::string(line), 0.0);
    }
    const std::string prevFinish = acc.metaFinish;
    accumulateMeta(std::string(line), acc.metaModel, acc.metaFinish,
                   acc.metaPrompt, acc.metaCompletion, acc.metaTotal);
    // SSE 解析归 StreamManager(infra 内 Manager 之间不互相 include,走 Infra 总入口)
    std::vector<LlmChunk> chunks;
    Infra::instance().stream().parseChunks(ctx, line, chunks);
    // 只有「这一段才带来结束原因」时才补 chunk（acc.metaFinish 会一直保留到最后）。
    if (acc.metaFinish != prevFinish) appendFinishReasonChunk(&chunks, acc.metaFinish);
    for (auto& c : chunks) {
        if (acc.firstTokenMs < 0) acc.firstTokenMs = elapsed;
        const char* type = "other";
        if (c.kind == LlmChunk::Kind::ReasoningDelta) {
            acc.think += c.text;
            type = "think";
        } else if (c.kind == LlmChunk::Kind::TextDelta) {
            acc.content += c.text;
            type = "content";
        } else if (c.kind == LlmChunk::Kind::ToolCallDelta) {
            acc.toolcalls += renderToolCallXml(c.tool_call);
            type = "tool_call";
        } else if (c.kind == LlmChunk::Kind::Usage) {
            // token 消耗:不进 response 事件流(原始 SSE 行已在上面落盘),只透传给上层。
            cb(c);
            continue;
        } else if (c.kind == LlmChunk::Kind::Error) {
            // 🔴 服务端在**流里**报错（HTTP 200 + SSE 错误段）⇒ 记下来。
            //    记不住的话这一轮会以「content 空 / tool_calls 空」收尾，
            //    上层看不到任何出错痕迹 ⇒ 用户只看到模型在装死。
            if (!c.error_msg.empty()) acc.errMsg = c.error_msg;
        }
        // tps 估算：字符数/4 当 token 数，除以已耗时秒数
        const double secs = elapsed > 0 ? (double)elapsed / 1000.0 : 0.0;
        const double tps = (secs > 0 && c.kind == LlmChunk::Kind::TextDelta)
                         ? ((double)c.text.size() / 4.0) / secs : 0.0;
        llm_log::appendResponseEvent(ctx, (int)ctx.round_id, acc.index++, type, c.text, tps);
        cb(c);
    }
}

// 交换收口：llm_request(phase=result) + llm_trace 完整一行 + llm_content 分段块。
void finishExchange(const AgentContext& ctx, llm_log::Exchange& ex, const StreamAcc& acc,
                    std::string* err) {
    ex.ok = (err == nullptr || err->empty());
    ex.http_status = ex.ok ? 200 : 0;
    ex.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - acc.t0).count();
    ex.first_token_ms = acc.firstTokenMs;
    ex.response_body = acc.raw;
    ex.response_stream_raw = acc.raw;
    ex.parsed_content = acc.content;
    ex.parsed_think = acc.think;
    ex.parsed_toolcalls = acc.toolcalls;
    if (err && !err->empty()) ex.error = *err;
    if (!acc.metaModel.empty() || !acc.metaFinish.empty() || acc.metaPrompt >= 0 ||
        acc.metaCompletion >= 0 || acc.metaTotal >= 0) {
        json_mini::Value m = json_mini::Value::makeObject();
        m.obj["model"] = json_mini::Value::makeString(acc.metaModel);
        if (!acc.metaFinish.empty())
            m.obj["finish_reason"] = json_mini::Value::makeString(acc.metaFinish);
        if (acc.metaPrompt >= 0)
            m.obj["prompt_tokens"] = json_mini::Value::makeNumber((double)acc.metaPrompt);
        if (acc.metaCompletion >= 0)
            m.obj["completion_tokens"] = json_mini::Value::makeNumber((double)acc.metaCompletion);
        if (acc.metaTotal >= 0)
            m.obj["total_tokens"] = json_mini::Value::makeNumber((double)acc.metaTotal);
        ex.response_meta = json_mini::dump(m);
    }
    llm_log::appendExchange(ctx, ex);
}

// 拼最终请求 URL：base_url + 端点路径（没配 ⇒ /chat/completions）。
std::string buildChatUrl(const Resolved& llm) {
    std::string url = llm.base_url;
    if (!url.empty() && url.back() != '/') url += "/";
    std::string ep = llm.endpoint_path;
    if (!ep.empty() && ep.front() == '/') ep = ep.substr(1);
    url += ep.empty() ? "chat/completions" : ep;
    return url;
}

// 请求头：Content-Type + 可选 Authorization。
std::unordered_map<std::string, std::string> buildHeaders(const Resolved& llm) {
    std::unordered_map<std::string, std::string> headers{
        {"Content-Type", "application/json"},
    };
    if (!llm.api_key.empty()) headers["Authorization"] = "Bearer " + llm.api_key;
    return headers;
}

// 把服务端错误**提出来**并按语义分类（永久拒绝 vs 瞬时故障 ⇒ 上层决定重不重试）。
// 参数：model = 模型名；acc = 流累加器；transport_err = postStream 给的错误（可空）。
// 返回：分类后的错误文案（空 = 没有可上报的服务端错误）。
std::string collectServerError(const std::string& model, const StreamAcc& acc,
                               const std::string& transport_err) {
    if (acc.errMsg.empty()) return std::string();
    if (transport_err.empty() || transport_err.rfind("HTTP ", 0) == 0) {
        return llmErrorText(model, acc.errMsg);
    }
    return std::string();
}

}  // namespace

void LlmManager::streamChat(const AgentContext& ctx,
                            const Request& req,
                            StreamCallback cb,
                            std::string* err) {
    auto llm = resolveLlm(ctx);
    // 实际发送的 model 以 req.model 为准(req 由 Prompt.build 灌入),缺省用 ctx.llm
    const std::string& model = !req.model.empty() ? req.model : llm.model;
    // 🔴 没有模型就别发请求：否则会带着硬编码兜底端点（api.openai.com）真发出去 ——
    //    本机 DNS 常把它解析到不可达地址 ⇒ TCP 一直挂着 ⇒ 整个任务卡到超时（现场 180s+）。
    if (model.empty()) {
        if (err) {
            *err = std::string(kLlmLocalConfigErrorPrefix) +
                   "[no_model] 没有可用的模型：registry 里没有默认模型，也没有 LLM_MODEL 环境变量。"
                   "请先在「模型管理」里配置模型，或设置 LLM_MODEL / LLM_BASE_URL。";
        }
        return;
    }
    const std::string body = buildRequestBody(req, model);
    const std::string url = buildChatUrl(llm);
    const auto headers = buildHeaders(llm);

    // LLM 请求阶段日志：llm_request(phase=request) + llm_msg 请求消息块。
    llm_log::Exchange ex;
    ex.round = (int)ctx.round_id;
    ex.url = url;
    ex.model = model;
    ex.request_body = body;
    ex.request_prompt = req.system_prompt;
    llm_log::appendRequest(ctx, ex);

    StreamAcc acc;
    acc.metaModel = model;
    acc.t0 = std::chrono::steady_clock::now();
    HttpManager::instance().postStream(
        // 🔴 必须传**真实 ctx**：单轮总时长上限（ctx.round_timeout_ms）从它读。
        //    传空 ctx ⇒ 拿到默认值 ⇒ 用户配的上限永远不生效（现场：配 3 秒也掐不断）。
        ctx, url, headers, body,
        [cb, &ctx, &acc](std::string_view line, bool last) {
            if (last) return;
            handleStreamLine(ctx, line, acc, cb);
        }, err);

    // 🔴 服务端在**流里**报错时 HTTP 状态仍是 200 ⇒ postStream 给的 err 是空的，
    //    必须在这里把流里的错误**提出来**（否则看起来像「模型什么都没干」）。
    // 🔴 错误处置口径（分类 / 两级预算 / 退避 / 文案）集中在 llm_error_policy.h。
    const std::string server_err =
        collectServerError(model, acc, err ? *err : std::string());
    if (!server_err.empty() && err) *err = server_err;
    finishExchange(ctx, ex, acc, err);
}

std::string LlmManager::callOnce(const AgentContext& ctx,
                                  const Request& req,
                                  std::string* err) {
    std::string text;
    std::string e;
    streamChat(ctx, req, [&](const LlmChunk& c) {
        if (c.kind == LlmChunk::Kind::TextDelta) text += c.text;
    }, &e);
    if (err) *err = e;
    return text;
}

void LlmManager::logToolCall(const AgentContext& ctx, int round, int index,
                              const ToolCall& tc, long long start_ms) {
    llm_log::ToolCallLog t;
    t.action = tc.name;
    t.params = tc.arguments_json;
    t.output = tc.result;
    t.error = tc.error;
    t.ok = tc.ok;
    t.duration_ms = tc.duration_ms;
    t.start_ms = start_ms;
    llm_log::appendToolCall(ctx, round, index, t);
}

std::vector<ToolCall> LlmManager::parseTextToolCalls(const AgentContext& ctx,
                                                      const std::string& content) {
    return llm::parseToolCallsFromText(content, resolveLlm(ctx).model);
}

std::string LlmManager::stripTextToolCalls(const AgentContext& ctx,
                                            const std::string& content) {
    return llm::stripToolCallText(content, resolveLlm(ctx).model);
}

llm::ToolArgRepair LlmManager::repairToolCallArgs(const AgentContext& ctx,
                                                   std::vector<ToolCall>* calls,
                                                   const std::string& content) {
    return llm::repairToolCallArgs(calls, content);
}

int LlmManager::stripInvalidToolCalls(std::vector<Message>* messages) {
    return llm::stripInvalidToolCalls(messages);
}

bool LlmManager::isRequestFormatError(const std::string& err) {
    return agent::infra::isRequestFormatError(err);
}

std::string LlmManager::classifyErrorCause(const std::string& err) {
    return agent::infra::classifyErrorCause(err);
}

bool LlmManager::shouldRetryLlm(const LlmRetryPolicy& policy, std::string_view err, int retries_in_round) {
    return agent::infra::shouldRetryLlm(policy, err, retries_in_round);
}

bool LlmManager::llmMsgBudgetExceeded(const LlmRetryPolicy& policy, int retries_in_round) {
    return agent::infra::llmMsgBudgetExceeded(policy, retries_in_round);
}

long long LlmManager::llmRetryBackoffMs(int retry_index, long long base_ms) {
    return agent::infra::llmRetryBackoffMs(retry_index, base_ms);
}

std::string LlmManager::llmRetryBudgetExceededText(int limit, int used) {
    return agent::infra::llmRetryBudgetExceededText(limit, used);
}

Message LlmManager::buildToolMessage(const AgentContext& ctx, const ToolCall& tc,
                                      int round_no, int seq, int total) {
    return llm::buildToolMessage(tc, round_no, seq, total, llm::envelopeOptions(ctx));
}

}  // namespace agent::infra
