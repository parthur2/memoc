// infra/llm/tool_text.cpp —— 正文协议文本 → 工具调用（格式见 tool_text.h）
// 解析失败一律降级（返回空 / 原样返回），绝不抛异常：正文解析在 LLM 主路径上。
#include "infra/llm/tool_text.h"

#include "support/json_mini.h"

#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace agent::infra::llm {

namespace {

// prompt 里的协议标签带 U+200B 零宽字符（既有做法），模型照抄也会带 —— 先统一去掉。
constexpr const char* kZeroWidth = "\xE2\x80\x8B";

std::string normalize(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s.compare(i, 3, kZeroWidth) == 0) { i += 3; continue; }
        out += s[i++];
    }
    return out;
}

// JSON 字符串转义（拼 arguments_json 用）。
std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

// 从 i（指向 '{'）做括号平衡扫描，返回该对象的结束下标（含 '}'）；未闭合返回 npos。
// 字符串感知：引号内的大括号不计，转义后的字符不计。
size_t matchBrace(const std::string& s, size_t i) {
    int depth = 0;
    bool in_str = false, esc = false;
    for (size_t j = i; j < s.size(); ++j) {
        const char c = s[j];
        if (in_str) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') in_str = true;
        else if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) return j;
    }
    return std::string::npos;
}

// 单个 JSON 对象 → 工具调用。认 name/function/action + arguments/parameters（对象）。
bool jsonToolCall(const std::string& obj_text, ToolCall* tc) {
    json_mini::Value v;
    try { v = json_mini::parse(obj_text); } catch (...) { return false; }
    if (!v.isObject()) return false;
    std::string name;
    for (const char* k : {"name", "function", "action"}) {
        if (const json_mini::Value* n = v.get(k)) { name = n->asString(); break; }
    }
    if (name.empty()) return false;
    for (const char* k : {"arguments", "parameters"}) {
        const json_mini::Value* args = v.get(k);
        if (!args || !args->isObject()) continue;
        tc->name = name;
        tc->arguments_json = json_mini::dump(*args);
        return true;
    }
    return false;
}

// 逐个 '{' 平衡扫描：模型可能把多个调用挤在一行，也可能换行分隔；
// 不是工具调用的 JSON（步骤清单等）跳过，垃圾文本不影响其它调用。
void scanJsonCalls(const std::string& s, std::vector<ToolCall>* out,
                   std::vector<std::pair<size_t, size_t>>* spans) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '{') continue;
        const size_t j = matchBrace(s, i);
        if (j == std::string::npos) break;
        ToolCall tc;
        if (jsonToolCall(s.substr(i, j - i + 1), &tc)) {
            out->push_back(tc);
            spans->push_back({i, j + 1});
        }
        i = j;
    }
}

// XML 实体反转义（&lt; &gt; &amp; &quot; &apos;）。
std::string unescapeXml(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        if (s.compare(i, 4, "&lt;") == 0)   { out += '<';  i += 3; continue; }
        if (s.compare(i, 4, "&gt;") == 0)   { out += '>';  i += 3; continue; }
        if (s.compare(i, 5, "&amp;") == 0)  { out += '&';  i += 4; continue; }
        if (s.compare(i, 6, "&quot;") == 0) { out += '"';  i += 5; continue; }
        if (s.compare(i, 6, "&apos;") == 0) { out += '\''; i += 5; continue; }
        out += s[i];
    }
    return out;
}

// XML 块 → 工具调用：<function=NAME> 内若干 <parameter=KEY>VALUE</parameter>。
bool xmlToolCall(const std::string& block, ToolCall* tc) {
    const size_t f = block.find("<function=");
    if (f == std::string::npos) return false;
    const size_t name_end = block.find('>', f);
    if (name_end == std::string::npos) return false;
    tc->name = block.substr(f + 10, name_end - f - 10);
    while (!tc->name.empty() && std::isspace((unsigned char)tc->name.back())) tc->name.pop_back();
    if (tc->name.empty()) return false;
    std::string args = "{";
    bool any = false;
    size_t p = block.find("<parameter=", f);
    while (p != std::string::npos) {
        const size_t key_end = block.find('>', p);
        if (key_end == std::string::npos) break;
        const std::string key = block.substr(p + 11, key_end - p - 11);
        const size_t val_end = block.find("</parameter>", key_end);
        if (val_end == std::string::npos) break;
        const std::string val = unescapeXml(block.substr(key_end + 1, val_end - key_end - 1));
        if (any) args += ",";
        args += "\"" + jsonEscape(key) + "\":\"" + jsonEscape(val) + "\"";
        any = true;
        p = block.find("<parameter=", val_end);
    }
    // 🔴 **零参数的工具调用必须被认**。
    //    `<function=agent_list></function>` 这种写法没有 <parameter=...>，
    //    旧实现直接 `return false` ⇒ 整段工具调用被**静默丢弃** ⇒
    //    所有「参数全可选」的工具（agent_list / conv_list / conv_roundlist）
    //    在 XML 正文协议下**完全不可用**（模型明明写了调用，却什么都没发生）。
    tc->arguments_json = any ? (args + "}") : "{}";
    return true;
}

// 扫描 <tool_call>…</tool_call> 块（标签已归一化）。
void scanXmlCalls(const std::string& s, std::vector<ToolCall>* out,
                  std::vector<std::pair<size_t, size_t>>* spans) {
    const std::string open = "<tool_call>";
    const std::string close = "</tool_call>";
    size_t i = 0;
    while ((i = s.find(open, i)) != std::string::npos) {
        const size_t e = s.find(close, i);
        if (e == std::string::npos) break;
        ToolCall tc;
        if (xmlToolCall(s.substr(i, e - i), &tc)) {
            out->push_back(tc);
            spans->push_back({i, e + close.size()});
        }
        i = e + close.size();
    }
}

// 两种协议都扫：先按模型对应的协议，扫不出再试另一种（模型不守规矩时的兜底）。
void scanAll(const std::string& s, ToolCallProtocol proto, std::vector<ToolCall>* out,
             std::vector<std::pair<size_t, size_t>>* spans) {
    if (proto == ToolCallProtocol::JsonCompat) {
        scanJsonCalls(s, out, spans);
        if (out->empty()) scanXmlCalls(s, out, spans);
    } else {
        scanXmlCalls(s, out, spans);
        if (out->empty()) scanJsonCalls(s, out, spans);
    }
}

}  // namespace

std::vector<ToolCall> parseToolCallsFromText(const std::string& content,
                                              const std::string& model) {
    std::vector<ToolCall> out;
    if (content.empty()) return out;
    std::vector<std::pair<size_t, size_t>> spans;
    scanAll(normalize(content), toolCallProtocolFor(model), &out, &spans);
    return out;
}

std::vector<ToolCall> parseToolCallsWithProtocol(const std::string& content,
                                                  ToolCallProtocol proto) {
    std::vector<ToolCall> out;
    if (content.empty()) return out;
    std::vector<std::pair<size_t, size_t>> spans;
    scanAll(normalize(content), proto, &out, &spans);
    return out;
}

std::string stripToolCallText(const std::string& content, const std::string& model) {
    if (content.empty()) return content;
    const std::string s = normalize(content);
    std::vector<ToolCall> calls;
    std::vector<std::pair<size_t, size_t>> spans;
    scanAll(s, toolCallProtocolFor(model), &calls, &spans);
    if (spans.empty()) return content;
    std::string out;
    size_t last = 0;
    for (const auto& sp : spans) {
        out.append(s, last, sp.first - last);
        last = sp.second;
    }
    out.append(s, last, s.size() - last);
    return out;
}

}  // namespace agent::infra::llm
