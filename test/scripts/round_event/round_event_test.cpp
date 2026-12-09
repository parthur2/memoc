// round_event_test.cpp —— 独立验证「LLM chunk 类型 → 业务事件类型」映射
// 被测对象 = src/agent/product/round/round_kind.h(生产代码同一份字节,纯函数零依赖)。
// 🔴 回归背景(2026-10-20):新增 Usage kind 时 publishChunk 漏处理 ⇒ 幽灵 RoundStart ⇒ 助手回复丢失。
#include "product/round/round_kind.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name) {
    if (ok) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << "\n";
    }
}

using agent::infra::LlmChunk;
using agent::product::AgentEventKind;
using agent::product::chunkEventKind;

// 取事件类型;不发事件的 kind 返回空串。
std::string kindOf(LlmChunk::Kind k) {
    AgentEventKind ek = AgentEventKind::TextDelta;
    if (!chunkEventKind(k, &ek)) return "<none>";
    switch (ek) {
        case AgentEventKind::RoundStart:        return "RoundStart";
        case AgentEventKind::RoundEnd:          return "RoundEnd";
        case AgentEventKind::ReasoningDelta:    return "ReasoningDelta";
        case AgentEventKind::TextDelta:         return "TextDelta";
        case AgentEventKind::ToolCallDelta:     return "ToolCallDelta";
        case AgentEventKind::ToolCallStart:     return "ToolCallStart";
        case AgentEventKind::ToolExecuting:     return "ToolExecuting";
        case AgentEventKind::ToolResult:        return "ToolResult";
        case AgentEventKind::Token:             return "Token";
        case AgentEventKind::Log:               return "Log";
        case AgentEventKind::Step:              return "Step";
        case AgentEventKind::RoundEvent:        return "RoundEvent";
        case AgentEventKind::Progress:          return "Progress";
        case AgentEventKind::Mode:              return "Mode";
        case AgentEventKind::Attention:         return "Attention";
        case AgentEventKind::GuardAbort:        return "GuardAbort";
        default:                                return "<other>";
    }
}

// ---- 1. 各 chunk 类型的映射 ----
void test_mapping() {
    std::cout << "[1] chunk → 事件类型映射\n";
    check(kindOf(LlmChunk::Kind::ReasoningDelta) == "ReasoningDelta", "ReasoningDelta → ReasoningDelta");
    check(kindOf(LlmChunk::Kind::TextDelta) == "TextDelta", "TextDelta → TextDelta");
    check(kindOf(LlmChunk::Kind::ToolCallDelta) == "ToolCallDelta", "ToolCallDelta → ToolCallDelta");
    check(kindOf(LlmChunk::Kind::ToolCallComplete) == "ToolCallStart", "ToolCallComplete → ToolCallStart");
    check(kindOf(LlmChunk::Kind::Error) == "GuardAbort", "Error → GuardAbort");
}

// ---- 2. 不发事件的 chunk 类型 ----
void test_no_event() {
    std::cout << "[2] 不产生业务事件的 chunk\n";
    check(kindOf(LlmChunk::Kind::Done) == "<none>", "Done → 不发事件");
    check(kindOf(LlmChunk::Kind::Usage) == "<none>", "Usage → 不发事件(只随 RoundEnd 上行)");
    AgentEventKind ek = AgentEventKind::TextDelta;
    check(!chunkEventKind(LlmChunk::Kind::Usage, &ek), "chunkEventKind(Usage) 返回 false");
    check(!chunkEventKind(LlmChunk::Kind::Done, &ek), "chunkEventKind(Done) 返回 false");
}

// ---- 3. 🔴 幽灵 RoundStart 回归:任何 chunk 类型都不得映射成 RoundStart ----
void test_no_phantom_round_start() {
    std::cout << "[3] 幽灵 RoundStart 回归(漏处理 ⇒ 正文被清空)\n";
    const std::vector<LlmChunk::Kind> all = {
        LlmChunk::Kind::ReasoningDelta, LlmChunk::Kind::TextDelta,
        LlmChunk::Kind::ToolCallDelta,  LlmChunk::Kind::ToolCallComplete,
        LlmChunk::Kind::Usage,          LlmChunk::Kind::Done,
        LlmChunk::Kind::Error};
    bool all_ok = true;
    for (auto k : all) {
        if (kindOf(k) == "RoundStart") {
            all_ok = false;
            std::cout << "    ↳ 幽灵 RoundStart: " << kindOf(k) << "\n";
        }
    }
    check(all_ok, "没有任何 chunk 类型映射成 RoundStart");
}

// ---- 4. 穷举性:新增 LlmChunk::Kind 时必须同步补映射 ----
void test_enum_exhaustive() {
    std::cout << "[4] LlmChunk::Kind 穷举性\n";
    // ReasoningDelta/TextDelta/ToolCallDelta/ToolCallComplete/Usage/Done/Error
    const int known = 7;
    check(static_cast<int>(LlmChunk::Kind::Error) + 1 == known,
          "LlmChunk::Kind 取值个数 = 7(新增 kind 必须同步补映射)");
}

// ---- 5. 空指针保护 ----
void test_null_out() {
    std::cout << "[5] 空指针保护\n";
    check(!chunkEventKind(LlmChunk::Kind::TextDelta, nullptr), "out == nullptr → 返回 false 不崩");
}

}  // namespace

int main() {
    std::cout << "==== round_event_test ====\n";
    test_mapping();
    test_no_event();
    test_no_phantom_round_start();
    test_enum_exhaustive();
    test_null_out();
    std::cout << "================================\n";
    std::cout << "PASS=" << g_pass << "  FAIL=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}
