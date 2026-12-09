// model_profile_test.cpp —— 按模型登记的 LLM 行为档案（model_profile/）的回归测试。
// 覆盖：登记表匹配（最长子串优先 / 大小写不敏感 / 未命中默认）/ 兼容层等价 / mimo 改 JSON。
// 断言：每项独立 PASS/FAIL；任一 FAIL → 退出码 1。
#include <cstdio>
#include <string>

#include "infra/llm/model_profile/model_profile.h"
#include "infra/llm/section_protocol.h"
#include "infra/llm/tool_protocol.h"

using agent::infra::llm::ModelProfile;
using agent::infra::llm::ToolCallProtocol;

namespace {

int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.empty() ? "" : " | ", detail.c_str());
    std::fflush(stdout);
    if (!ok) g_fail++;
}

bool isJson(const std::string& model) {
    return agent::infra::llm::modelProfileFor(model).tool_protocol == ToolCallProtocol::JsonCompat;
}

// 首批登记表的协议（mimo 系改 JSON，其余保持原状）。
void testRegistry() {
    check(isJson("mimo-v2.6-flash"), "mimo-v2.6-flash ⇒ json（D1 拍板）");
    check(isJson("mimo-v2.6"), "mimo-v2.6 ⇒ json");
    check(isJson("mimo-v2.6-preview"), "mimo-v2.6-preview ⇒ json");
    check(isJson("mimo"), "mimo（不带版本）⇒ json");
    check(isJson("MiniMax-M2"), "minimax 系 ⇒ json（保持现状）");
    check(!isJson("deepseek-v3"), "deepseek 系 ⇒ xml（保持现状）");
    check(!isJson("qwen27B"), "qwen 系 ⇒ xml（显式登记防漂移）");
    check(!isJson("gpt-4o"), "未登记模型 ⇒ 默认 xml");
}

// 匹配规则：大小写不敏感 + 最长子串优先（版本粒度）。
void testMatching() {
    check(isJson("MIMO-V2.6-FLASH"), "大小写不敏感", "MIMO-V2.6-FLASH");
    check(agent::infra::llm::modelProfileFor("MIMO-V2.6-FLASH").matched == "mimo-v2.6",
          "命中更长的登记键（mimo-v2.6 胜过 mimo）",
          agent::infra::llm::modelProfileFor("MIMO-V2.6-FLASH").matched);
    check(agent::infra::llm::modelProfileFor("mimo").matched == "mimo",
          "不带版本时命中 mimo 兜底行", agent::infra::llm::modelProfileFor("mimo").matched);
    check(agent::infra::llm::modelProfileFor("unknown-model-xyz").matched.empty(),
          "未命中 ⇒ matched 为空（默认档案）");
}

// 默认档案：XML + 下发原生 tools。
void testDefaults() {
    const ModelProfile d = agent::infra::llm::modelProfileFor("unknown-model-xyz");
    check(d.tool_protocol == ToolCallProtocol::XmlToolCall, "默认档案协议 = XML");
    check(d.native_tools, "默认档案下发原生 tools");
    check(agent::infra::llm::modelProfileFor("mimo-v2.6-flash").native_tools,
          "mimo 档案下发原生 tools（首批全 true）");
}

// 兼容层：toolCallProtocolFor 与档案恒等；section 形态跟随工具协议。
void testCompatLayer() {
    const char* models[] = {"mimo-v2.6-flash", "mimo", "minimax-M2", "deepseek-v3", "qwen27B", "zzz"};
    bool same = true;
    bool section_same = true;
    for (const char* m : models) {
        const auto by_profile = agent::infra::llm::modelProfileFor(m).tool_protocol;
        const auto by_legacy = agent::infra::llm::toolCallProtocolFor(m);
        if (by_profile != by_legacy) same = false;
        const bool json = by_profile == ToolCallProtocol::JsonCompat;
        if (agent::infra::llm::sectionJsonProtocol(m) != json) section_same = false;
    }
    check(same, "兼容层 toolCallProtocolFor 与档案恒等");
    check(section_same, "section 形态跟随工具协议（同一张表）");
    check(std::string(agent::infra::llm::toolProtocolKey(ToolCallProtocol::JsonCompat)) == "json" &&
              std::string(agent::infra::llm::toolProtocolKey(ToolCallProtocol::XmlToolCall)) == "xml",
          "协议键仍是 json / xml");
}

}  // namespace

int main() {
    testRegistry();
    testMatching();
    testDefaults();
    testCompatLayer();
    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return g_fail == 0 ? 0 : 1;
}
