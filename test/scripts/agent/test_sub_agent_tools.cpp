// test_sub_agent_tools.cpp —— 验证 11 个调度工具的纯逻辑(入参解析/信封/截断/状态映射)
// 不连真 LLM、不连真库:只测可单测的纯函数(参数解析、subid 解析、JSON 组装、截断、状态词)。
#include "product/subagent/sub_agent_tools.h"
#include "product/subagent/sub_agent_types.h"

#include <iostream>
#include <string>
#include <vector>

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

// ---- 1. 入参解析 ----
void test_parse_args() {
    std::cout << "[1] 入参解析\n";
    json_mini::Value args;
    std::string err;
    check(parseArgs("{\"title\":\"t\",\"agent_id\":3}", &args, &err), "合法 JSON 对象解析成功", err);
    check(strField(args, "title") == "t", "title 取值正确");
    check(intField(args, "agent_id", 0) == 3, "agent_id 取值正确");
    check(!parseArgs("{不是 JSON}", &args, &err), "坏 JSON 解析失败");
    check(!err.empty(), "坏 JSON 填了错误原因");
    check(!parseArgs("[1,2]", &args, &err), "非对象入参解析失败");
    check(parseArgs("", &args, &err), "空入参按空对象处理");
}

// ---- 2. subid 列表解析 ----
void test_parse_subid_list() {
    std::cout << "[2] subid 列表解析\n";
    std::string err;
    json_mini::Value s = json_mini::Value::makeString("7,8,9");
    check(parseSubIdList(s, &err) == std::vector<long long>({7, 8, 9}), "逗号分隔字符串");
    json_mini::Value arr = json_mini::Value::makeArray();
    arr.arr.push_back(json_mini::Value::makeString("3"));
    arr.arr.push_back(json_mini::Value::makeNumber(4));
    check(parseSubIdList(arr, &err) == std::vector<long long>({3, 4}), "数组(字符串+数字)");
    json_mini::Value one = json_mini::Value::makeNumber(11);
    check(parseSubIdList(one, &err) == std::vector<long long>({11}), "单个数字");
    json_mini::Value bad = json_mini::Value::makeBool(true);
    check(parseSubIdList(bad, &err).empty(), "非法类型返回空列表");
}

// ---- 3. 长文本截断 ----
void test_truncate() {
    std::cout << "[3] 长文本截断\n";
    const std::string short_text = "短文本";
    check(truncateForLLM(short_text, 100) == short_text, "短文本原样返回");
    const std::string long_text(5000, 'A');
    const std::string cut = truncateForLLM(long_text, 1000);
    check(cut.size() < long_text.size(), "长文本被截短", std::to_string(cut.size()));
    check(has(cut, "已省略"), "标注了省略字节数");
    check(has(cut, "保留头尾各一半"), "标注了头尾各一半");
    check(cut.find('A') != std::string::npos, "保留了头部内容");
    const std::string cut2 = truncateForLLM(long_text, 0);
    check(cut2.size() <= 21000, "max_bytes=0 走兜底上限(20000)", std::to_string(cut2.size()));
}

// ---- 4. JSON 信封 ----
void test_envelope() {
    std::cout << "[4] JSON 信封\n";
    const auto bad = failTool("参数缺失");
    check(!bad.ok, "失败信封标记 ok=false");
    check(has(bad.output, "\"ok\":false"), "失败信封含 ok:false", bad.output);
    check(has(bad.output, "参数缺失"), "失败信封含原因", bad.output);
    json_mini::Value obj = json_mini::Value::makeObject();
    obj.obj["ok"] = json_mini::Value::makeBool(true);
    obj.obj["subid"] = json_mini::Value::makeNumber(7);
    const auto good = okTool(obj);
    check(good.ok, "成功信封标记 ok=true");
    check(has(good.output, "\"subid\":7"), "成功信封带业务字段", good.output);
}

// ---- 5. 状态词映射 ----
void test_status_text() {
    std::cout << "[5] 状态词映射\n";
    check(std::string(runStatusText(0)) == "created", "0=created");
    check(std::string(runStatusText(1)) == "running", "1=running");
    check(std::string(runStatusText(2)) == "done", "2=done");
    check(std::string(runStatusText(3)) == "failed", "3=failed");
    check(std::string(runStatusText(4)) == "interrupted", "4=interrupted");
    check(std::string(runStatusText(9)) == "unknown", "未知状态=unknown");
}

// ---- 6. 工具清单 ----
void test_tool_defs() {
    std::cout << "[6] 11 个工具的定义\n";
    const auto defs = toolDefs();
    check(defs.size() == 11, "共 11 个工具", std::to_string(defs.size()));
    const std::vector<std::string> expect = {
        "agent_invoke", "agent_spawn", "agent_wait", "agent_resume", "agent_cancel",
        "agent_list", "agent_result", "agent_history",
        "conv_list", "conv_messages", "conv_roundlist"};
    bool all = true;
    for (const auto& name : expect) {
        bool found = false;
        for (const auto& d : defs) {
            if (d.name == name) found = true;
        }
        if (!found) all = false;
    }
    check(all, "11 个工具名齐全");
    bool schema_ok = true;
    for (const auto& d : defs) {
        if (d.description.empty() || d.parameters_json.empty()) schema_ok = false;
        if (!has(d.parameters_json, "\"type\"")) schema_ok = false;
    }
    check(schema_ok, "每个工具都有描述与 JSON Schema");
}

// ---- 7. 纯逻辑辅助 ----
void test_helpers() {
    std::cout << "[7] 摘要抽取与截断\n";
    const std::string body = "正文开始<resultsummary>做完了三件事</resultsummary>正文结束";
    check(extractResultSummary(body) == "做完了三件事", "抽出 <resultsummary> 正文");
    check(extractResultSummary("没有标签").empty(), "没有标签返回空串");
    const std::string zh(600, '字');
    check(clipByChars(zh, 300).size() < zh.size(), "按字符数截断(不是字节)");
    check(isSchedulerTool("agent_invoke"), "agent_invoke 是调度工具");
    check(!isSchedulerTool("shell"), "shell 不是调度工具");
}

// ---- 8. 子 Agent 的轮次上限口径 ----
void test_child_max_rounds() {
    std::cout << "[8] 子 Agent 轮次上限口径\n";
    check(childMaxRounds(50) == 50, "子 Agent 与主 Agent 同一个 max_rounds");
    check(childMaxRounds(20) == 20, "父会话给 20 就用 20（不压得更小）");
    check(childMaxRounds(0) == agent::infra::kDefaultMaxRounds,
          "父会话没给上限时回落内核默认值（与主 Agent 同一条）");
}

}  // namespace

int main() {
    std::cout << "==== sub_agent_tools_test ====\n";
    test_parse_args();
    test_parse_subid_list();
    test_truncate();
    test_envelope();
    test_status_text();
    test_tool_defs();
    test_helpers();
    test_child_max_rounds();
    std::cout << "================================\n";
    std::cout << "PASS=" << g_pass << "  FAIL=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}
