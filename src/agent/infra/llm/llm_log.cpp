// infra/llm/llm_log.cpp —— LLM 日志落盘实现（格式见 llm_log.h）
// 落盘失败一律静默：日志绝不能把 LLM 主路径拖挂。
#include "infra/llm/llm_log.h"

#include "support/json_mini.h"
#include "support/text_util.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace agent::infra::llm_log {

namespace {

// 全局锁：多 session 并发 append 时避免行交错。
std::mutex& logMu() { static std::mutex m; return m; }

// append-only 落盘（二进制模式：不替内容做换行转换，调用方自带 \n）。
void appendText(const std::string& path, const std::string& text) {
    if (path.empty() || text.empty()) return;
    try {
        std::ofstream f(path, std::ios::app | std::ios::binary);
        if (!f) return;
        f.write(text.data(), (std::streamsize)text.size());
    } catch (...) { /* 静默 */ }
}

// 写一行 JSON（json_mini::dump 的 key 是 std::map → 天然字母序，与参考样本一致）。
void appendJsonLine(const std::string& path, const json_mini::Value& v) {
    appendText(path, json_mini::dump(v) + "\n");
}

// 本地时间 ISO（YYYY-MM-DDTHH:MM:SS）。
std::string isoNow() {
    auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", &tmv);
    return ts;
}

// 会话标识：per-session 日志的路由键（参考格式里的 uuid 位）。
std::string sessionUuid(const AgentContext& ctx) {
    if (!ctx.session_id.empty()) return ctx.session_id;
    return "cid" + std::to_string(ctx.conversation_id);
}

// 文本块的头部：==== ISO round=N uuid=... ====
std::string blockHeader(const AgentContext& ctx, int round) {
    return "==== " + isoNow() + "  round=" + std::to_string(round) +
           "  uuid=" + sessionUuid(ctx) + " ====\n";
}

// 跳过一段 JSON 值（字符串/对象/数组/字面量），返回其结束位置。
size_t skipJsonValue(const std::string& s, size_t i) {
    while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
    if (i >= s.size()) return i;
    if (s[i] == '"') {
        ++i;
        while (i < s.size()) {
            if (s[i] == '\\') { i += 2; continue; }
            if (s[i] == '"') return i + 1;
            ++i;
        }
        return i;
    }
    if (s[i] == '{' || s[i] == '[') {
        const char open = s[i];
        const char close = (open == '{') ? '}' : ']';
        int depth = 0;
        while (i < s.size()) {
            if (s[i] == '"') { i = skipJsonValue(s, i); continue; }
            if (s[i] == open) ++depth;
            else if (s[i] == close) { --depth; if (depth == 0) return i + 1; }
            ++i;
        }
        return i;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}') ++i;
    return i;
}

// 顶层对象的 key 出现顺序（json_mini 的对象是 map，解析后已丢顺序，这里从原文取回）。
std::vector<std::string> topLevelKeys(const std::string& s) {
    std::vector<std::string> keys;
    size_t i = s.find('{');
    if (i == std::string::npos) return keys;
    ++i;
    while (i < s.size()) {
        while (i < s.size() && (std::isspace((unsigned char)s[i]) || s[i] == ',')) ++i;
        if (i >= s.size() || s[i] != '"') break;
        const size_t start = ++i;
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) { i += 2; continue; }
            ++i;
        }
        keys.push_back(s.substr(start, i - start));
        if (i < s.size()) ++i;
        while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
        if (i < s.size() && s[i] == ':') ++i;
        i = skipJsonValue(s, i);
    }
    return keys;
}

// 参数值数组：按参数 JSON 原文里的出现顺序取值（key 对不上时退回字母序）。
json_mini::Value paramsArray(const std::string& args_json) {
    json_mini::Value arr = json_mini::Value::makeArray();
    if (args_json.empty()) return arr;
    try {
        json_mini::Value root = json_mini::parse(args_json);
        if (!root.isObject()) return arr;
        bool matched = true;
        for (const std::string& k : topLevelKeys(args_json)) {
            const json_mini::Value* v = root.get(k);
            if (!v) { matched = false; break; }
            arr.arr.push_back(*v);
        }
        if (!matched) {
            arr = json_mini::Value::makeArray();
            for (const auto& kv : root.obj) arr.arr.push_back(kv.second);
        }
    } catch (...) { /* 解析失败就留空数组 */ }
    return arr;
}

// token 占用行：prompt 按全部消息内容估算，tools 按工具定义估算。
std::string tokenSummary(const std::string& request_body) {
    long long promptTok = 0;
    long long toolsTok = 0;
    try {
        json_mini::Value root = json_mini::parse(request_body);
        const json_mini::Value* msgs = root.get("messages");
        if (msgs && msgs->isArray()) {
            std::string all;
            for (size_t i = 0; i < msgs->size(); ++i) {
                const json_mini::Value* m = msgs->at(i);
                if (!m) continue;
                const json_mini::Value* c = m->get("content");
                if (c) all += c->asString("");
            }
            promptTok = (long long)memoc::util::estimateTokensFromChars(all);
        }
        const json_mini::Value* tools = root.get("tools");
        if (tools && tools->isArray()) {
            toolsTok = (long long)memoc::util::estimateTokensFromChars(json_mini::dump(*tools));
        }
    } catch (...) { }
    return "prompt 占用 " + std::to_string(promptTok) + " tokens"
         + ", tools 占用 " + std::to_string(toolsTok) + " tokens\n";
}

// 把 request_body 里的 messages 展开成 [role]\n内容 的可读文本。
std::string expandMessages(const std::string& request_body) {
    std::string out;
    bool wroteAny = false;
    try {
        json_mini::Value root = json_mini::parse(request_body);
        const json_mini::Value* msgs = root.get("messages");
        if (msgs && msgs->isArray() && msgs->size() > 0) {
            for (size_t i = 0; i < msgs->size(); ++i) {
                const json_mini::Value* m = msgs->at(i);
                if (!m) continue;
                const json_mini::Value* rv = m->get("role");
                const json_mini::Value* cv = m->get("content");
                const std::string role = rv ? rv->asString("") : "";
                const std::string content = cv ? cv->asString("") : "";
                out += "[" + (role.empty() ? "?" : role) + "]\n";
                out += content;
                if (content.empty() || content.back() != '\n') out += "\n";
                out += "\n";
                wroteAny = true;
            }
        }
    } catch (...) { /* 解析失败就退回原文 */ }
    if (!wroteAny) {
        out = request_body;
        if (out.empty() || out.back() != '\n') out += "\n";
    }
    return out;
}

}  // namespace

void appendRequest(const AgentContext& ctx, const Exchange& ex) {
    if (ctx.log_paths.llm_request.empty() && ctx.log_paths.llm_msg.empty()) return;
    const std::string uuid = sessionUuid(ctx);
    if (!ctx.log_paths.llm_request.empty()) {
        json_mini::Value line = json_mini::Value::makeObject();
        line.obj["phase"] = json_mini::Value::makeString("request");
        line.obj["round"] = json_mini::Value::makeNumber((double)ex.round);
        line.obj["url"] = json_mini::Value::makeString(ex.url);
        line.obj["model"] = json_mini::Value::makeString(ex.model);
        line.obj["request_prompt"] = json_mini::Value::makeString(ex.request_prompt);
        line.obj["request_body"] = json_mini::Value::makeString(ex.request_body);
        line.obj["uuid"] = json_mini::Value::makeString(uuid);
        std::lock_guard<std::mutex> g(logMu());
        appendJsonLine(ctx.log_paths.llm_request, line);
    }
    if (ctx.log_paths.llm_msg.empty()) return;
    std::string out = blockHeader(ctx, ex.round);
    out += tokenSummary(ex.request_body);
    out += "--- request ---\n";
    out += expandMessages(ex.request_body);
    out += "\n";
    std::lock_guard<std::mutex> g(logMu());
    appendText(ctx.log_paths.llm_msg, out);
}

void appendResponseEvent(const AgentContext& ctx, int round, int index,
                          const std::string& type, const std::string& text, double tps) {
    if (ctx.log_paths.llm_response.empty()) return;
    char tpsBuf[32];
    std::snprintf(tpsBuf, sizeof(tpsBuf), "%.2f", tps);
    json_mini::Value line = json_mini::Value::makeObject();
    line.obj["index"] = json_mini::Value::makeNumber((double)index);
    line.obj["round"] = json_mini::Value::makeNumber((double)round);
    line.obj["text"] = json_mini::Value::makeString(text);
    line.obj["tps"] = json_mini::Value::makeString(tpsBuf);
    line.obj["type"] = json_mini::Value::makeString(type);
    line.obj["uuid"] = json_mini::Value::makeString(sessionUuid(ctx));
    std::lock_guard<std::mutex> g(logMu());
    appendJsonLine(ctx.log_paths.llm_response, line);
}

void appendExchange(const AgentContext& ctx, const Exchange& ex) {
    const std::string uuid = sessionUuid(ctx);
    if (!ctx.log_paths.llm_request.empty()) {
        json_mini::Value line = json_mini::Value::makeObject();
        line.obj["phase"] = json_mini::Value::makeString("result");
        line.obj["round"] = json_mini::Value::makeNumber((double)ex.round);
        line.obj["url"] = json_mini::Value::makeString(ex.url);
        line.obj["model"] = json_mini::Value::makeString(ex.model);
        line.obj["ok"] = json_mini::Value::makeBool(ex.ok);
        line.obj["http_status"] = json_mini::Value::makeNumber((double)ex.http_status);
        line.obj["latency_ms"] = json_mini::Value::makeNumber((double)ex.latency_ms);
        line.obj["uuid"] = json_mini::Value::makeString(uuid);
        if (!ex.error.empty()) line.obj["error"] = json_mini::Value::makeString(ex.error);
        std::lock_guard<std::mutex> g(logMu());
        appendJsonLine(ctx.log_paths.llm_request, line);
    }
    if (!ctx.log_paths.llm_trace.empty()) {
        json_mini::Value line = json_mini::Value::makeObject();
        line.obj["round"] = json_mini::Value::makeNumber((double)ex.round);
        line.obj["ok"] = json_mini::Value::makeBool(ex.ok);
        line.obj["url"] = json_mini::Value::makeString(ex.url);
        line.obj["model"] = json_mini::Value::makeString(ex.model);
        line.obj["latency_ms"] = json_mini::Value::makeNumber((double)ex.latency_ms);
        line.obj["first_token_ms"] = json_mini::Value::makeNumber((double)ex.first_token_ms);
        line.obj["request_prompt"] = json_mini::Value::makeString(ex.request_prompt);
        line.obj["request_body"] = json_mini::Value::makeString(ex.request_body);
        line.obj["response_body"] = json_mini::Value::makeString(ex.response_body);
        line.obj["response_stream_raw"] = json_mini::Value::makeString(ex.response_stream_raw);
        line.obj["response_meta"] = json_mini::Value::makeString(ex.response_meta);
        line.obj["parsed_content"] = json_mini::Value::makeString(ex.parsed_content);
        line.obj["parsed_think"] = json_mini::Value::makeString(ex.parsed_think);
        line.obj["parsed_toolcalls"] = json_mini::Value::makeString(ex.parsed_toolcalls);
        line.obj["uuid"] = json_mini::Value::makeString(uuid);
        if (!ex.error.empty()) line.obj["error"] = json_mini::Value::makeString(ex.error);
        std::lock_guard<std::mutex> g(logMu());
        appendJsonLine(ctx.log_paths.llm_trace, line);
    }
    if (ctx.log_paths.llm_content.empty()) return;
    std::string out = blockHeader(ctx, ex.round);
    out += "--- think ---\n" + ex.parsed_think + "\n";
    out += "--- content ---\n" + ex.parsed_content + "\n";
    if (!ex.parsed_toolcalls.empty()) out += "--- tool_calls ---\n" + ex.parsed_toolcalls + "\n";
    std::lock_guard<std::mutex> g(logMu());
    appendText(ctx.log_paths.llm_content, out);
}

void appendToolCall(const AgentContext& ctx, int round, int index, const ToolCallLog& t) {
    if (ctx.log_paths.llm_tool.empty()) return;
    json_mini::Value line = json_mini::Value::makeObject();
    line.obj["action"] = json_mini::Value::makeString(t.action);
    line.obj["duration_ms"] = json_mini::Value::makeNumber((double)t.duration_ms);
    line.obj["index"] = json_mini::Value::makeNumber((double)index);
    line.obj["ok"] = json_mini::Value::makeBool(t.ok);
    line.obj["output"] = json_mini::Value::makeString(t.output);
    line.obj["params"] = paramsArray(t.params);
    line.obj["round"] = json_mini::Value::makeNumber((double)round);
    line.obj["start_ms"] = json_mini::Value::makeNumber((double)t.start_ms);
    line.obj["status"] = json_mini::Value::makeString(t.ok ? "done" : "failed");
    if (!t.error.empty()) line.obj["error"] = json_mini::Value::makeString(t.error);
    line.obj["uuid"] = json_mini::Value::makeString(sessionUuid(ctx));
    std::lock_guard<std::mutex> g(logMu());
    appendJsonLine(ctx.log_paths.llm_tool, line);
}

}  // namespace agent::infra::llm_log
