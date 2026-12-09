// tool_args_test.cpp —— 工具参数归一（入口统一处理）的回归测试。
// 覆盖:纯归一函数（schema 驱动 / 数组与对象下钻 / 认不出就报错）+ 经工具入口的端到端
//       （file_read / sleep / shell / grep_search 的字符串数值照样生效、非数字被拒且不执行）。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_result.h"
#include "infra/tool/toolsmanager/tool_args.h"
#include "infra/tool/toolsmanager/tools_manager.h"
#include "support/json_mini.h"

using agent::infra::AgentContext;
using agent::infra::ToolCall;
using agent::infra::ToolResult;

namespace {

int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.empty() ? "" : " | ", detail.c_str());
    std::fflush(stdout);
    if (!ok) g_fail++;
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

/// 归一一个参数对象，返回错误原因（空串 = 归一成功）。
std::string normalize(const std::string& schema, const std::string& args_json) {
    json_mini::Value args = json_mini::parse(args_json);
    return agent::infra::tool_args::normalizeNumericArgs("t", schema, &args);
}

/// 归一后某个键的 JSON 文本（查是不是变成了数字）。
std::string after(const std::string& schema, const std::string& args_json, const std::string& key) {
    json_mini::Value args = json_mini::parse(args_json);
    agent::infra::tool_args::normalizeNumericArgs("t", schema, &args);
    const json_mini::Value* v = args.get(key);
    return v ? json_mini::dump(*v) : std::string();
}

/// 布尔归一后的错误原因（空串 = 成功）。
std::string normalizeBool(const std::string& schema, const std::string& args_json) {
    json_mini::Value args = json_mini::parse(args_json);
    return agent::infra::tool_args::normalizeBooleanArgs("t", schema, &args);
}

/// 布尔归一后某个键的 JSON 文本。
std::string afterBool(const std::string& schema, const std::string& args_json, const std::string& key) {
    json_mini::Value args = json_mini::parse(args_json);
    agent::infra::tool_args::normalizeBooleanArgs("t", schema, &args);
    const json_mini::Value* v = args.get(key);
    return v ? json_mini::dump(*v) : std::string();
}

/// 造一个临时项目目录（一个带内容的文件）。
std::filesystem::path makeProject() {
    auto base = std::filesystem::temp_directory_path() / "memoc_tool_args_test";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    std::ofstream(base / "a.txt") << "0123456789abcdefghij\nsecond line\n";
    return base;
}

/// 造一个绑定了工具基线的上下文（工具入口按 session 取工具清单）。
AgentContext makeCtx(const std::string& project_dir) {
    AgentContext ctx;
    ctx.session_id = "tool_args_test";
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    ctx.project_dir = project_dir;
    agent::infra::ToolsManager::instance().setBaseline(ctx.session_id,
                                                       agent::infra::builtinToolBaseline(),
                                                       {});
    return ctx;
}

/// 经工具入口调一次工具。
ToolResult callTool(const AgentContext& ctx, const std::string& name, const std::string& args) {
    ToolCall tc;
    tc.name = name;
    tc.arguments_json = args;
    return agent::infra::ToolsManager::instance().execute(ctx, tc);
}

}  // namespace

// 纯归一函数：schema 声明 integer/number 的属性，字符串写法要变成数字。
static void testNormalizeUnit() {
    const std::string kInt = R"({"type":"object","properties":{"n":{"type":"integer"}}})";
    const std::string kNum = R"({"type":"object","properties":{"n":{"type":"number"}}})";
    const std::string kStr = R"({"type":"object","properties":{"s":{"type":"string"}}})";
    check(after(kInt, R"({"n":"1000"})", "n") == "1000", "字符串整数 → 数字");
    check(after(kNum, R"({"n":"0.5"})", "n") == "0.5", "字符串小数 → 数字");
    check(after(kInt, R"({"n":7})", "n") == "7", "本来就是数字 ⇒ 不动");
    check(after(kStr, R"({"s":"1000"})", "s") == "\"1000\"", "schema 说它是字符串 ⇒ 不动");
    check(after(kInt, R"({"n":null})", "n") == "null", "null ⇒ 不动（当作没给）");
    check(after(kInt, R"({})", "n").empty(), "没给这个参数 ⇒ 不产出");
}

// 认不出数字 ⇒ 报错（不静默当默认值）；错误里要点名工具与参数。
static void testBadNumber() {
    const std::string kInt = R"({"type":"object","properties":{"n":{"type":"integer"}}})";
    const std::string err = normalize(kInt, R"({"n":"abc"})");
    check(!err.empty(), "认不出的数值参数被拒", err);
    check(contains(err, "[bad_param]"), "错误带 [bad_param] 标记", err);
    check(contains(err, " n "), "错误点名了参数", err);
    check(normalize(kInt, R"({"n":5})").empty(), "数字不该被拒");
    check(normalize("", R"({"n":"abc"})").empty(), "没有 schema ⇒ 不归一也不拦");
}

// 数组与对象：数字藏在数组元素 / 嵌套对象里也要归一。
static void testNested() {
    const std::string kArr = R"({"type":"object","properties":{"ids":{"type":"array","items":{"type":"integer"}}}})";
    const std::string kObj = R"({"type":"object","properties":{"t":{"type":"array","items":)"
                             R"({"type":"object","properties":{"id":{"type":"number"}}}}}})";
    check(after(kArr, R"({"ids":["1","2"]})", "ids") == "[1,2]", "数组里的字符串数字 → 数字");
    check(after(kObj, R"({"t":[{"id":"7"}]})", "t") == R"([{"id":7}])",
          "嵌套对象里的字符串数字 → 数字");
    check(!normalize(kArr, R"({"ids":["1","x"]})").empty(), "数组里有认不出的 ⇒ 整次被拒");
}

// 经入口端到端：file_read / sleep / grep_search 的字符串数值照样生效。
static void testThroughEntry(const AgentContext& ctx) {
    ToolResult r = callTool(ctx, "file_read", R"({"path":"a.txt","offset":"5"})");
    check(r.ok && contains(r.output, "offset=5"), "file_read 的字符串 offset 生效",
          r.output.substr(0, 160));

    r = callTool(ctx, "sleep", R"({"seconds":"0.5"})");
    check(r.ok && contains(r.output, "slept 0.5"), "sleep 的字符串 seconds 生效", r.output);

    r = callTool(ctx, "shell", R"({"cmd":"echo hello-args","timeout_ms":"5000"})");
    check(r.ok && contains(r.output, "hello-args"), "shell 的字符串 timeout_ms 生效",
          r.output.substr(0, 120));

    r = callTool(ctx, "grep_search", R"({"pattern":"second","max_matches":"1"})");
    check(r.ok && contains(r.output, "匹配 1 处"), "grep_search 的字符串 max_matches 生效",
          r.output.substr(0, 160));
}

// 认不出的数值参数在入口被拒：报错 + **工具没有执行**。
static void testEntryRejects(const AgentContext& ctx) {
    ToolResult r = callTool(ctx, "shell", R"({"cmd":"echo SHOULD_NOT_RUN","timeout_ms":"abc"})");
    check(!r.ok && contains(r.error, "[bad_param]"), "非数字 timeout_ms 被入口拒", r.error);
    check(!contains(r.output, "SHOULD_NOT_RUN"), "被拒的调用没有执行工具", r.output);

    r = callTool(ctx, "grep_read", R"({"cache_id":"deadbeef","offset":"abc"})");
    check(!r.ok && contains(r.error, "[bad_param]"), "非数字 offset 被入口拒", r.error);
    check(contains(r.error, "grep_read"), "错误点名了工具", r.error);
}

// 布尔归一：schema 声明 boolean 的属性，字符串写法要变成布尔。
static void testBooleanUnit() {
    const std::string kBool = R"({"type":"object","properties":{"b":{"type":"boolean"}}})";
    const std::string kStr = R"({"type":"object","properties":{"s":{"type":"string"}}})";
    check(afterBool(kBool, R"({"b":"true"})", "b") == "true", "字符串 true → 布尔");
    check(afterBool(kBool, R"({"b":"false"})", "b") == "false", "字符串 false → 布尔");
    check(afterBool(kBool, R"({"b":"1"})", "b") == "true", "字符串 1 → 布尔");
    check(afterBool(kBool, R"({"b":"0"})", "b") == "false", "字符串 0 → 布尔");
    check(afterBool(kBool, R"({"b":"YES"})", "b") == "true", "字符串 YES（不分大小写）→ 布尔");
    check(afterBool(kBool, R"({"b":true})", "b") == "true", "本来就是布尔 ⇒ 不动");
    check(afterBool(kStr, R"({"s":"true"})", "s") == "\"true\"", "schema 说它是字符串 ⇒ 不动");
    check(afterBool(kBool, R"({"b":null})", "b") == "null", "null ⇒ 不动（当作没给）");
    check(afterBool(kBool, R"({})", "b").empty(), "没给这个参数 ⇒ 不产出");
}

// 认不出布尔 ⇒ 报错（不静默当默认值）。
static void testBadBoolean() {
    const std::string kBool = R"({"type":"object","properties":{"b":{"type":"boolean"}}})";
    const std::string err = normalizeBool(kBool, R"({"b":"maybe"})");
    check(!err.empty(), "认不出的布尔参数被拒", err);
    check(contains(err, "[bad_param]"), "错误带 [bad_param] 标记", err);
    check(contains(err, " b "), "错误点名了参数", err);
    check(normalizeBool(kBool, R"({"b":true})").empty(), "正常布尔不该被拒");
}

// 经入口端到端：布尔字符串参数照样生效（grep_search 的 filter_ignored）。
static void testBooleanThroughEntry(const AgentContext& ctx) {
    ToolResult r = callTool(ctx, "grep_search", R"({"pattern":"second","filter_ignored":"false"})");
    check(r.ok, "grep_search 的字符串 filter_ignored 被接受", r.error);
    r = callTool(ctx, "grep_search", R"({"pattern":"second","filter_ignored":"maybe"})");
    check(!r.ok && contains(r.error, "[bad_param]"), "认不出的布尔在入口被拒", r.error);
}

int main() {
    const auto base = makeProject();
    const std::string root = base.string();
    const AgentContext ctx = makeCtx(root);

    testNormalizeUnit();
    testBadNumber();
    testNested();
    testBooleanUnit();
    testBadBoolean();
    testThroughEntry(ctx);
    testBooleanThroughEntry(ctx);
    testEntryRejects(ctx);

    std::error_code ec;
    std::filesystem::remove_all(base, ec);

    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return g_fail == 0 ? 0 : 1;
}
