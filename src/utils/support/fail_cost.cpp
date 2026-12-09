// utils/support/fail_cost.cpp —— 失败成本编解码实现（JSON 走 json_mini，零外部依赖）。
#include "support/fail_cost.h"

#include "support/json_mini.h"

#include <string>

namespace memoc::util::failcost {

namespace {

// 人类可读文本压成单行（换行/回车 ⇒ 空格）；保证「首行 = 人类可读文本」。
std::string oneLine(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back((c == '\n' || c == '\r') ? ' ' : c);
    return out;
}

// 成本 → JSON 对象（字段名与后端回包字段同名）。
json_mini::Value costToJson(const Cost& c) {
    json_mini::Value v = json_mini::Value::makeObject();
    v.obj["usage_tokens"] = json_mini::Value::makeNumber((double)c.usage_tokens);
    v.obj["performtk"] = json_mini::Value::makeNumber(c.performtk);
    v.obj["duration_ms"] = json_mini::Value::makeNumber((double)c.duration_ms);
    v.obj["rounds"] = json_mini::Value::makeNumber((double)c.rounds);
    v.obj["failed_rounds"] = json_mini::Value::makeNumber((double)c.failed_rounds);
    return v;
}

// JSON 对象 → 成本（缺字段 ⇒ 0，不编数）。
Cost costFromJson(const json_mini::Value& v) {
    Cost c;
    const json_mini::Value* p = v.get("usage_tokens");
    if (p) c.usage_tokens = (long long)p->asNumber();
    p = v.get("performtk");
    if (p) c.performtk = p->asNumber();
    p = v.get("duration_ms");
    if (p) c.duration_ms = (long long)p->asNumber();
    p = v.get("rounds");
    if (p) c.rounds = (long long)p->asNumber();
    p = v.get("failed_rounds");
    if (p) c.failed_rounds = (long long)p->asNumber();
    return c;
}

// errormsg 里以 '{' 开头的行（结构化段）；没有 ⇒ 空串。
std::string jsonPartOf(const std::string& s) {
    size_t pos = 0;
    while (pos <= s.size()) {
        const size_t nl = s.find('\n', pos);
        const size_t end = (nl == std::string::npos ? s.size() : nl);
        const std::string line = s.substr(pos, end - pos);
        const size_t b = line.find_first_not_of(" \t");
        if (b != std::string::npos && line[b] == '{') return line.substr(b);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return std::string();
}

}  // namespace

std::string encode(const std::string& human, const Cost& cost) {
    json_mini::Value root = json_mini::Value::makeObject();
    root.obj["cost"] = costToJson(cost);
    std::string text = oneLine(human);
    if (text.empty()) text = "子 Agent 执行失败";
    return text + "\n" + json_mini::dump(root);
}

bool decode(const std::string& errormsg, Cost* out) {
    const std::string part = jsonPartOf(errormsg);
    if (part.empty()) return false;
    try {
        const json_mini::Value root = json_mini::parse(part);
        const json_mini::Value* c = root.get("cost");
        if (!c || !c->isObject()) return false;
        if (out) *out = costFromJson(*c);
        return true;
    } catch (...) {
        return false;
    }
}

std::string humanText(const std::string& errormsg) {
    const size_t nl = errormsg.find('\n');
    return nl == std::string::npos ? errormsg : errormsg.substr(0, nl);
}

}  // namespace memoc::util::failcost
