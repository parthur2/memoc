// project_bridge_json.cpp —— 回包构造与入参取值：本子分发器所有命令共用的最小工具集。
// 独立成 TU 的理由：它只依赖 json_mini（零 CEF / 零 storage）⇒ 可被单测直接链接，
// 生产命令（如 load_session_subagents）才能进「真库 + 真回包」的端到端断言。
#include "project_bridge_internal.h"

#include "support/json_mini.h"

#include <cstdlib>
#include <string>
#include <vector>

namespace midware {

using json_mini::Value;

// ---------------- 回包构造 ----------------
// 一律用 json_mini 组对象再 dump：手拼字符串在「值里带引号/反斜杠」时（Windows 路径必有）
// 就是一次静默 JSON 破裂。reqId 统一在 res() 里补，handler 只负责业务字段。

Value num(long long v) { return Value::makeNumber(static_cast<double>(v)); }
Value str(const std::string& s) { return Value::makeString(s); }
Value boolean(bool b) { return Value::makeBool(b); }
Value obj() { return Value::makeObject(); }
Value arr() { return Value::makeArray(); }

std::string res(Value o, int reqId) {
    o.obj["reqId"] = num(reqId);
    return json_mini::dump(o);
}

// 成功回包：{ok:true, ...}
std::string okRes(Value o, int reqId) {
    o.obj["ok"] = boolean(true);
    return res(std::move(o), reqId);
}

// 失败回包：{ok:false, msg}（reason 非空时另带 reason）
std::string errRes(const std::string& msg, int reqId, const std::string& reason) {
    Value o = obj();
    o.obj["ok"] = boolean(false);
    o.obj["msg"] = str(msg);
    if (!reason.empty()) o.obj["reason"] = str(reason);
    return res(std::move(o), reqId);
}

// 失败回包（**带定位 ID**）：用户 2026-11-01 要求「返回的错误把 ID 都带上」。
// 🔴 错误回包只有一句话（"该消息在本会话下不存在"）时，没法知道是哪个会话的哪条消息 ⇒ 排查只能猜。
// 参数：msg = 错误文案；reqId = 请求号；reason = 错误分类（可空）；ids = 定位 ID 集合。
std::string errResWithIds(const std::string& msg, int reqId, const std::string& reason,
                          const ErrorIds& ids) {
    Value o = obj();
    o.obj["ok"] = boolean(false);
    o.obj["msg"] = str(msg);
    if (!reason.empty()) o.obj["reason"] = str(reason);
    if (ids.project_id != 0) o.obj["project_id"] = num(ids.project_id);
    if (!ids.conversation_id.empty()) o.obj["conversation_id"] = str(ids.conversation_id);
    if (ids.msg_id != 0) o.obj["msg_id"] = num(ids.msg_id);
    if (ids.subid != 0) o.obj["subid"] = num(ids.subid);
    if (ids.round_id != 0) o.obj["round_id"] = num(ids.round_id);
    if (!ids.module.empty()) o.obj["module"] = str(ids.module);
    return res(std::move(o), reqId);
}

// 从**入参**里抽定位 ID（project_id / conversation_id / message_id / subid / round_id）。
// 🔴 存在的意义：让每个失败回包都能带上「是哪个会话的哪条消息」⇒ 排查不用猜。
// 参数：a = 命令入参；module = 错误所属模块（命令名）。返回：定位 ID 集合。
ErrorIds errorIdsOf(const Value& a, const std::string& module) {
    ErrorIds ids;
    ids.module = module;
    ids.project_id = getLL(a, "project_id");
    ids.conversation_id = getStr(a, "conversation_id");
    ids.msg_id = getLL(a, "message_id");
    ids.subid = getLL(a, "subid");
    ids.round_id = getLL(a, "round_id");
    return ids;
}

// 给**失败回包**补上定位 ID（就地改写 result 里的 JSON）。
// 🔴 只改 ok=false 的回包（成功回包不带错误信息 ⇒ 不用污染）；放在**分发层**统一做 ⇒ 所有命令都受益。
// 参数：result = 回包 JSON（改写）；a = 命令入参（ID 的来源）；module = 错误所属模块。
bool injectErrorIds(std::string& result, const Value& a, const std::string& module) {
    if (result.empty()) return false;
    try {
        Value o = json_mini::parse(result);
        if (!o.isObject()) return false;
        const Value* okv = o.get("ok");
        if (!okv || okv->type != Value::Bool || okv->b) return false;
        const ErrorIds ids = errorIdsOf(a, module);
        if (ids.project_id != 0) o.obj["project_id"] = num(ids.project_id);
        if (!ids.conversation_id.empty()) o.obj["conversation_id"] = str(ids.conversation_id);
        if (ids.msg_id != 0) o.obj["msg_id"] = num(ids.msg_id);
        if (ids.subid != 0) o.obj["subid"] = num(ids.subid);
        if (ids.round_id != 0) o.obj["round_id"] = num(ids.round_id);
        if (!module.empty()) o.obj["module"] = str(module);
        result = json_mini::dump(o);
        return true;
    } catch (...) {
        return false;
    }
}

// ---------------- 入参 ----------------
// ArgumentList[2] 是参数 JSON。空串（无参命令）/解析失败（前端拼错）→ 空对象，
// 让后续 get(...) 返回 nullptr 走"缺参"分支，不要再抛异常穿过 CEF 边界。
Value argObj(const std::string& raw) {
    if (raw.empty()) return obj();
    try {
        Value v = json_mini::parse(raw);
        return v.isObject() ? v : obj();
    } catch (const std::exception&) {
        return obj();
    }
}

// 取长整型字段（Number 或数字字符串都接受 —— 前端有时把 id 拼成字符串）。
long long getLL(const Value& o, const std::string& key, long long dflt) {
    const Value* v = o.get(key);
    if (!v) return dflt;
    if (v->type == Value::Number) return static_cast<long long>(v->num);
    if (v->type == Value::String) return std::strtoll(v->str.c_str(), nullptr, 10);
    return dflt;
}

std::string getStr(const Value& o, const std::string& key, const std::string& dflt) {
    const Value* v = o.get(key);
    if (!v || v->type != Value::String) return dflt;
    return v->str;
}

// 取字符串数组字段（load_session_logs 的 types: ["tool","mcp"]）。缺字段 / 非数组 / 元素非
// 字符串一律跳过，不 throw —— 与 argObj 的「解析失败回空对象」同一口径。
std::vector<std::string> getStrArr(const Value& o, const std::string& key) {
    std::vector<std::string> out;
    const Value* v = o.get(key);
    if (!v || !v->isArray()) return out;
    out.reserve(v->arr.size());
    for (const auto& it : v->arr)
        if (it.type == Value::String) out.push_back(it.str);
    return out;
}

// 数组 → JSON 数组值（回包里的数组字段统一走它）。
Value arrOf(const std::vector<Value>& rows) {
    Value a = Value::makeArray();
    a.arr = rows;
    return a;
}

// 字符串数组 → JSON 数组值。
std::vector<Value> strs(const std::vector<std::string>& v) {
    std::vector<Value> out;
    out.reserve(v.size());
    for (const auto& s : v) out.push_back(str(s));
    return out;
}

}  // namespace midware
