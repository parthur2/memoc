// test_sub_agent_history.cpp —— 验证「整轮工具调用 JSON 的解析」
// 覆盖:一轮里多个工具调用的解析(名字/入参/成功标志/耗时/输出原文)与坏输入的兜底。
#include "product/subagent/sub_agent_history.h"

#include "infra/infra.h"
#include "storage/model/entity/round.h"

#include <iostream>
#include <string>

using namespace agent::product::subagent;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "  [PASS] " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "  [FAIL] " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

bool has(const std::string& s, const std::string& sub) {
    return s.find(sub) != std::string::npos;
}

// ---- 1. 整轮工具调用 JSON 解析 ----
void test_parse_tool_calls() {
    std::cout << "[1] 整轮工具调用 JSON 解析\n";
    const std::string json =
        R"([{"id":"c1","name":"shell","input":{"cmd":"dir"},"ok":true,"error":"","duration_ms":120,"output":"ok"}])";
    const auto calls = parseToolCalls(json);
    check(calls.size() == 1, "解析出 1 个工具调用", std::to_string(calls.size()));
    if (calls.empty()) return;
    check(calls[0].name == "shell", "工具名正确");
    check(calls[0].id == "c1", "工具调用 id 正确");
    check(calls[0].ok, "成功标志正确");
    check(calls[0].duration_ms == 120, "耗时正确");
    check(calls[0].result == "ok", "输出原文正确");
    check(has(calls[0].arguments_json, "cmd"), "入参被还原成 JSON 文本");
    check(parseToolCalls("").empty(), "空串解析为空");
    check(parseToolCalls("不是 JSON").empty(), "坏 JSON 解析为空");
}

}  // namespace

int main() {
    std::cout << "==== sub_agent_history_test ====\n";
    std::string err;
    if (!agent::infra::Infra::instance().init(&err)) {
        std::cout << "[FAIL] Infra 初始化失败: " << err << "\n";
        return 1;
    }
    test_parse_tool_calls();
    std::cout << "================================\n";
    std::cout << "PASS=" << g_pass << "  FAIL=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}
