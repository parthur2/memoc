// test_sub_agent_tool_args.cpp —— 验证 10 个调度工具的入参解析与错误路径
// 覆盖:parseArgs / parseSubIdList / 每个工具的必填缺失与类型不对。
#include "product/subagent/sub_agent_tools.h"
#include "product/subagent/sub_agent_types.h"

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "storage/product/bridge/facade/storage.h"

#include <filesystem>
#include <iostream>
#include <string>

using namespace agent::product::subagent;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "PASS " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "FAIL " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

// 测试用的存储根(基于源文件路径自定位 ⇒ 不写死绝对路径)。
std::string runRoot() {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::path(__FILE__).parent_path();
    return (dir / "_run" / "args").string();
}

// 打开一个干净的存储库(错误路径也要能跑 ⇒ 必须先开库)。
bool openStorage(std::string* err) {
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(runRoot()), ec);
    std::filesystem::create_directories(std::filesystem::path(runRoot()), ec);
    return agent::storage::Storage::instance().open(runRoot(), err);
}

// 一个可用的会话上下文(pid=1 只是要在库里定位 project.db)。
agent::infra::AgentContext makeCtx() {
    agent::infra::AgentContext ctx;
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    ctx.session_id = "sid-args";
    return ctx;
}

// 调一次工具,返回执行结果。
agent::infra::ToolResult callTool(const std::string& tool, const std::string& args_json) {
    agent::infra::ToolCall tc;
    tc.name = tool;
    tc.arguments_json = args_json;
    return agent::product::subagent::run(makeCtx(), tc);
}

// 断言「失败信封」:ok=false + error 非空 + 输出是 ok:false 的 JSON。
void expectFail(const std::string& tool, const std::string& args_json, const std::string& what) {
    const auto r = callTool(tool, args_json);
    check(!r.ok, what + " ⇒ ok=false");
    check(!r.error.empty(), what + " ⇒ error 非空");
    check(r.output.find("\"ok\":false") != std::string::npos, what + " ⇒ 信封 ok:false", r.output);
    check(r.output.find("\"error\":") != std::string::npos, what + " ⇒ 信封含 error 字段", r.output);
}

// ---- 1. parseArgs ----
void test_parse_args() {
    std::cout << "-- parseArgs --\n";
    json_mini::Value args;
    std::string err;
    check(parseArgs("{\"title\":\"t\",\"agent_id\":3}", &args, &err), "合法 JSON 对象解析成功", err);
    check(strField(args, "title") == "t", "title 取值正确");
    check(intField(args, "agent_id", 0) == 3, "agent_id 取值正确");
    check(parseArgs("", &args, &err), "空入参按空对象处理");
    check(!parseArgs("{不是 JSON}", &args, &err), "坏 JSON 解析失败");
    check(!err.empty(), "坏 JSON 填了错误原因");
    check(!parseArgs("[1,2]", &args, &err), "数组入参解析失败");
    check(!parseArgs("\"字符串\"", &args, &err), "标量入参解析失败");
    check(!parseArgs("{}", nullptr, &err), "出参指针为空 ⇒ 解析失败");
    check(parseArgs("{}", &args, nullptr), "错误原因指针为空也能解析");
}

// ---- 2. parseSubIdList 的 4 种写法 ----
void test_parse_subid_list() {
    std::cout << "-- parseSubIdList --\n";
    std::string err;
    check(parseSubIdList(json_mini::Value::makeString("7"), &err) == std::vector<long long>({7}),
          "写法① \"7\"");
    check(parseSubIdList(json_mini::Value::makeString("7,8"), &err) == std::vector<long long>({7, 8}),
          "写法② \"7,8\"");
    json_mini::Value strs = json_mini::Value::makeArray();
    strs.arr.push_back(json_mini::Value::makeString("7"));
    strs.arr.push_back(json_mini::Value::makeString("8"));
    check(parseSubIdList(strs, &err) == std::vector<long long>({7, 8}), "写法③ [\"7\",\"8\"]");
    json_mini::Value nums = json_mini::Value::makeArray();
    nums.arr.push_back(json_mini::Value::makeNumber(7));
    nums.arr.push_back(json_mini::Value::makeNumber(8));
    check(parseSubIdList(nums, &err) == std::vector<long long>({7, 8}), "写法④ [7,8]");
}

// ---- 3. parseSubIdList 的非法输入 ----
void test_parse_subid_list_bad() {
    std::cout << "-- parseSubIdList 非法输入 --\n";
    std::string err;
    err.clear();
    check(parseSubIdList(json_mini::Value::makeString(""), &err).empty(), "空串 ⇒ 空列表");
    check(err.empty(), "空串不报错(当没给)");
    check(parseSubIdList(json_mini::Value::makeString("abc"), &err).empty(), "非数字串 ⇒ 空列表");
    check(parseSubIdList(json_mini::Value::makeString("-3"), &err).empty(), "负数被丢弃");
    check(parseSubIdList(json_mini::Value::makeString("7,abc,8"), &err) == std::vector<long long>({7, 8}),
          "混合串只取合法数字");
    err.clear();
    check(parseSubIdList(json_mini::Value::makeBool(true), &err).empty(), "布尔类型 ⇒ 空列表");
    check(!err.empty(), "布尔类型填了错误原因");
}

// ---- 4. agent_invoke 的入参 ----
void test_invoke_args() {
    std::cout << "-- agent_invoke --\n";
    expectFail("agent_invoke", "{\"message\":\"m\",\"agent_id\":1}", "缺 title");
    expectFail("agent_invoke", "{\"title\":\"t\",\"agent_id\":1}", "缺 message");
    expectFail("agent_invoke", "{\"title\":\"t\",\"message\":\"m\"}", "缺 agent_id");
    expectFail("agent_invoke", "{\"title\":123,\"message\":\"m\",\"agent_id\":1}", "title 类型不对");
    expectFail("agent_invoke", "{\"title\":\"t\",\"message\":\"m\",\"agent_id\":0}", "agent_id 非正数");
    expectFail("agent_invoke", "{不是 JSON}", "入参不是合法 JSON");
}

// ---- 5. agent_spawn 的入参 ----
void test_spawn_args() {
    std::cout << "-- agent_spawn --\n";
    expectFail("agent_spawn", "{}", "缺 tasks");
    expectFail("agent_spawn", "{\"tasks\":[]}", "tasks 是空数组");
    expectFail("agent_spawn", "{\"tasks\":\"x\"}", "tasks 不是数组");
    expectFail("agent_spawn", "{\"tasks\":{\"title\":\"t\"}}", "tasks 是对象");
}

// ---- 6. agent_wait 的入参 ----
void test_wait_args() {
    std::cout << "-- agent_wait --\n";
    expectFail("agent_wait", "{\"subids\":true}", "subids 类型不对(布尔)");
    expectFail("agent_wait", "{\"subids\":{\"a\":1}}", "subids 类型不对(对象)");
    expectFail("agent_wait", "{不是 JSON}", "入参不是合法 JSON");
}

// ---- 7. agent_resume 的入参 ----
void test_resume_args() {
    std::cout << "-- agent_resume --\n";
    expectFail("agent_resume", "{}", "没给 subids 且当前消息里无可重开目标");
    expectFail("agent_resume", "{\"subids\":\"\"}", "subids 为空串");
    expectFail("agent_resume", "{\"subids\":true}", "subids 类型不对(布尔)");
    expectFail("agent_resume", "{\"subids\":\"abc\"}", "subids 全是非数字");
}

// ---- 8. agent_result 的入参 ----
void test_result_args() {
    std::cout << "-- agent_result --\n";
    expectFail("agent_result", "{}", "缺 subids");
    expectFail("agent_result", "{\"subids\":\"\"}", "subids 为空串");
    expectFail("agent_result", "{\"subids\":true}", "subids 类型不对(布尔)");
}

// ---- 9. agent_history 的入参 ----
void test_history_args() {
    std::cout << "-- agent_history --\n";
    expectFail("agent_history", "{\"stype\":0}", "缺 subid");
    expectFail("agent_history", "{\"subid\":0,\"stype\":0}", "subid 非正数");
    expectFail("agent_history", "{\"subid\":7,\"stype\":1}", "stype=1 缺 round_id");
    expectFail("agent_history", "{\"subid\":7,\"stype\":1,\"round_id\":0}", "stype=1 的 round_id 非正数");
}

// ---- 10. conv_messages 的入参 ----
void test_conv_messages_args() {
    std::cout << "-- conv_messages --\n";
    expectFail("conv_messages", "{}", "缺 conv_id");
    expectFail("conv_messages", "{\"conv_id\":0}", "conv_id 非正数");
    expectFail("conv_messages", "{\"conv_id\":\"abc\"}", "conv_id 类型不对(非数字串)");
}

// ---- 11. 无必填项的工具:入参解析成功即可 ----
void test_optional_args() {
    std::cout << "-- agent_list / conv_list / conv_roundlist --\n";
    json_mini::Value args;
    std::string err;
    check(parseArgs("{\"conv_id\":3,\"status\":\"done\"}", &args, &err), "agent_list 入参可解析");
    check(parseArgs("{\"limit\":10,\"offset\":0,\"keyword\":\"k\",\"project_id\":2}", &args, &err),
          "conv_list 入参可解析");
    check(parseArgs("{\"msg_id\":1,\"subid\":2,\"conv_id\":3}", &args, &err), "conv_roundlist 入参可解析");
    check(parseArgs("{\"subids\":\"1,2\",\"mode\":\"any\",\"timeout_sec\":5}", &args, &err),
          "agent_wait 入参可解析");
    check(parseArgs("{\"instruction\":\"继续\",\"timeout_sec\":5}", &args, &err), "agent_resume 入参可解析");
}

// ---- 12. 未知工具名 ----
void test_unknown_tool() {
    std::cout << "-- 未知工具名 --\n";
    const auto r = callTool("agent_不存在", "{}");
    check(!r.ok, "未知工具名 ⇒ ok=false");
    check(r.error.find("unknown") != std::string::npos, "错误文本含 unknown", r.error);
}

}  // namespace

int main() {
    std::cout << "==== sub_agent_tool_args_test ====\n";
    std::string err;
    if (!openStorage(&err)) {
        std::cout << "FAIL 打开存储库失败: " << err << "\n";
        return 1;
    }
    test_parse_args();
    test_parse_subid_list();
    test_parse_subid_list_bad();
    test_invoke_args();
    test_spawn_args();
    test_wait_args();
    test_resume_args();
    test_result_args();
    test_history_args();
    test_conv_messages_args();
    test_optional_args();
    test_unknown_tool();
    std::cout << "================================\n";
    std::cout << "== sub_agent_tool_args: " << g_pass << "/" << (g_pass + g_fail) << " PASS ==\n";
    return g_fail;
}
