// product/subagent/sub_agent_forward.cpp —— 子 Agent 事件转发器的实现
#include "product/subagent/sub_agent_forward.h"

#include "product/subagent/sub_agent_stream.h"

namespace agent::product::subagent {

namespace {

// 从工具入参 JSON 里取主目标字段（path / cmd / title …）。
std::string argField(const std::string& args_json, const char* key) {
    if (args_json.empty() || !key || !*key) return std::string();
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = args_json.find(needle);
    if (pos == std::string::npos) return std::string();
    pos = args_json.find(':', pos + needle.size());
    if (pos == std::string::npos) return std::string();
    ++pos;
    while (pos < args_json.size() && (args_json[pos] == ' ' || args_json[pos] == '\t')) ++pos;
    if (pos >= args_json.size() || args_json[pos] != '"') return std::string();
    ++pos;
    const size_t end = args_json.find('"', pos);
    if (end == std::string::npos) return std::string();
    return args_json.substr(pos, end - pos);
}

}  // namespace

SubAgentForwarder::SubAgentForwarder(std::string parent_sid, std::string tool_call_id,
                                     long long subid, std::string title)
    : parent_sid_(std::move(parent_sid)),
      tool_call_id_(std::move(tool_call_id)),
      subid_(subid),
      title_(std::move(title)) {}

SubAgentForwarder::~SubAgentForwarder() = default;

void SubAgentForwarder::send(const std::string& kind) {
    SubAgentEvent ev;
    ev.parent_sid = parent_sid_;
    ev.tool_call_id = tool_call_id_;
    ev.subid = subid_;
    ev.kind = kind;
    emitSubAgentEvent(ev);
}

void SubAgentForwarder::attach(agent::product::AgentEventBus& bus) {
    using Kind = agent::product::AgentEventKind;
    tokens_.push_back(bus.subscribe(Kind::TextDelta,
        [this](const agent::product::AgentEvent& e) { onText(e, "content"); }));
    tokens_.push_back(bus.subscribe(Kind::ReasoningDelta,
        [this](const agent::product::AgentEvent& e) { onText(e, "reasoning"); }));
    tokens_.push_back(bus.subscribe(Kind::RoundEvent,
        [this](const agent::product::AgentEvent& e) { onRoundEvent(e); }));
    tokens_.push_back(bus.subscribe(Kind::RoundEnd,
        [this](const agent::product::AgentEvent& e) { onRoundEnd(e); }));
    tokens_.push_back(bus.subscribe(Kind::ToolResult,
        [this](const agent::product::AgentEvent& e) { onToolResult(e); }));
    SubAgentEvent ev;
    ev.parent_sid = parent_sid_;
    ev.tool_call_id = tool_call_id_;
    ev.subid = subid_;
    ev.kind = "begin";
    ev.text = title_;
    emitSubAgentEvent(ev);
}

void SubAgentForwarder::detach(agent::product::AgentEventBus& bus) {
    for (auto t : tokens_) bus.unsubscribe(t);
    tokens_.clear();
}

void SubAgentForwarder::emitDone(const std::string& status) {
    SubAgentEvent ev;
    ev.parent_sid = parent_sid_;
    ev.tool_call_id = tool_call_id_;
    ev.subid = subid_;
    ev.kind = "done";
    ev.status = status;
    emitSubAgentEvent(ev);
}

void SubAgentForwarder::onText(const agent::product::AgentEvent& e, const char* kind) {
    SubAgentEvent ev;
    ev.parent_sid = parent_sid_;
    ev.tool_call_id = tool_call_id_;
    ev.subid = subid_;
    ev.kind = kind;
    ev.round = e.round_no;
    ev.text = e.text_delta;
    emitSubAgentEvent(ev);
}

void SubAgentForwarder::onRoundEvent(const agent::product::AgentEvent& e) {
    // 轮结束由 onRoundEnd 负责（RoundEnd 带完整轮快照：token / 速度）⇒ 这里只处理轮开始。
    if (!e.begin) return;
    SubAgentEvent ev;
    ev.parent_sid = parent_sid_;
    ev.tool_call_id = tool_call_id_;
    ev.subid = subid_;
    ev.kind = "round_begin";
    ev.round = e.round_no;
    emitSubAgentEvent(ev);
}

// 轮结束：RoundEnd 事件带**完整轮快照** ⇒ 取该轮的 token 消耗与输出速度。
// （RoundEnd 的 e.round_no 恒为 0 ⇒ 轮号取快照里的 round_id）
void SubAgentForwarder::onRoundEnd(const agent::product::AgentEvent& e) {
    SubAgentEvent ev;
    ev.parent_sid = parent_sid_;
    ev.tool_call_id = tool_call_id_;
    ev.subid = subid_;
    ev.kind = "round_end";
    ev.round = e.round.round_id;
    ev.tokens = e.round.usage_tokens;
    ev.tps = e.round.performtk;
    emitSubAgentEvent(ev);
}

void SubAgentForwarder::onToolResult(const agent::product::AgentEvent& e) {
    SubAgentEvent ev;
    ev.parent_sid = parent_sid_;
    ev.tool_call_id = tool_call_id_;
    ev.subid = subid_;
    ev.kind = "tool";
    ev.round = e.round_no;
    ev.action = e.tool_call.name;
    ev.target = argField(e.tool_call.arguments_json, "path");
    if (ev.target.empty()) ev.target = argField(e.tool_call.arguments_json, "cmd");
    if (ev.target.empty()) ev.target = argField(e.tool_call.arguments_json, "title");
    ev.output = e.tool_result.output;
    ev.err = e.tool_result.error;
    ev.ok = e.tool_result.ok;
    ev.ms = e.tool_result.duration_ms;
    ev.step = ++step_counter_;
    emitSubAgentEvent(ev);
}

}  // namespace agent::product::subagent
