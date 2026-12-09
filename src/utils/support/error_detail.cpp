// utils/support/error_detail.cpp —— 错误明细编解码实现（JSON 走 json_mini，零外部依赖）。
#include "support/error_detail.h"

#include "support/json_mini.h"

#include <ctime>

namespace memoc::util::errdetail {

namespace {

long long nowMs() {
    return static_cast<long long>(std::time(nullptr)) * 1000;
}

}  // namespace

std::string encode(const ErrorDetail& d) {
    if (d.reason.empty() && d.module.empty()) return std::string();
    json_mini::Value o = json_mini::Value::makeObject();
    if (!d.reason.empty()) o.obj["reason"] = json_mini::Value::makeString(d.reason);
    if (!d.module.empty()) o.obj["module"] = json_mini::Value::makeString(d.module);
    if (d.project_id != 0) o.obj["project_id"] = json_mini::Value::makeNumber((double)d.project_id);
    if (!d.conversation_id.empty())
        o.obj["conversation_id"] = json_mini::Value::makeString(d.conversation_id);
    if (d.msg_id != 0) o.obj["msg_id"] = json_mini::Value::makeNumber((double)d.msg_id);
    if (d.subid != 0) o.obj["subid"] = json_mini::Value::makeNumber((double)d.subid);
    if (d.round_id != 0) o.obj["round_id"] = json_mini::Value::makeNumber((double)d.round_id);
    o.obj["at_ms"] = json_mini::Value::makeNumber((double)(d.at_ms > 0 ? d.at_ms : nowMs()));
    std::string out;
    json_mini::dump(o, out);
    return out;
}

bool decode(std::string_view raw, ErrorDetail* out) {
    if (raw.empty() || !out) return false;
    try {
        const json_mini::Value v = json_mini::parse(std::string(raw));
        if (!v.isObject()) return false;
        ErrorDetail d;
        if (const json_mini::Value* p = v.get("reason")) d.reason = p->asString();
        if (const json_mini::Value* p = v.get("module")) d.module = p->asString();
        if (const json_mini::Value* p = v.get("conversation_id")) d.conversation_id = p->asString();
        if (const json_mini::Value* p = v.get("project_id")) d.project_id = (long long)p->asNumber();
        if (const json_mini::Value* p = v.get("msg_id")) d.msg_id = (long long)p->asNumber();
        if (const json_mini::Value* p = v.get("subid")) d.subid = (long long)p->asNumber();
        if (const json_mini::Value* p = v.get("round_id")) d.round_id = (long long)p->asNumber();
        if (const json_mini::Value* p = v.get("at_ms")) d.at_ms = (long long)p->asNumber();
        if (d.reason.empty() && d.module.empty()) return false;
        *out = d;
        return true;
    } catch (...) {
        return false;
    }
}

std::string summary(std::string_view raw) {
    ErrorDetail d;
    if (!decode(raw, &d)) {
        const size_t nl = raw.find('\n');
        return std::string(nl == std::string_view::npos ? raw : raw.substr(0, nl));
    }
    std::string out;
    if (!d.module.empty()) {
        out = "[" + d.module + "] ";
    }
    out += d.reason;
    return out;
}

}  // namespace memoc::util::errdetail
