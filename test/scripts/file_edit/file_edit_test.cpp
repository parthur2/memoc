// file_edit_test —— 内置工具 file_edit 的端到端回归（replace_all 与回执口径）。
// 覆盖：默认只改第一处 / replace_all 全改（布尔与字符串两种写法）/ 回执报真实匹配数
//       / 各类报错文案 / 越界拦截 / 非空白字符数口径 / 信封 hint 不误报「文件不存在」。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_result.h"
#include "infra/llm/tool_envelope.h"
#include "infra/tool/toolsmanager/tools_manager.h"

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

/// 取 meta 里的某个键的值（没有 ⇒ 空串）。
std::string metaOf(const ToolResult& r, const std::string& key) {
    for (const auto& kv : r.meta) {
        if (kv.first == key) return kv.second;
    }
    return std::string();
}

/// 读一个文件的内容。
std::string readFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

/// 写一个文件（**二进制**模式：文本模式在 Windows 下会写 \r\n，断言里的 \n 对不上）。
void writeFile(const std::filesystem::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(content.data(), (std::streamsize)content.size());
}

/// 造一个临时项目目录（含一份 3 处重复的目标文件）。
std::filesystem::path makeProject() {
    auto base = std::filesystem::temp_directory_path() / "memoc_file_edit_test";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    writeFile(base / "t.txt", "aaa\nkeep\naaa\nkeep\naaa\n");
    return base;
}

/// 造一个绑定了工具基线的上下文。
AgentContext makeCtx(const std::string& project_dir) {
    AgentContext ctx;
    ctx.session_id = "file_edit_test";
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    ctx.project_dir = project_dir;
    agent::infra::ToolsManager::instance().setBaseline(ctx.session_id,
                                                       agent::infra::builtinToolBaseline(),
                                                       {});
    return ctx;
}

/// 经工具入口调一次 file_edit。
ToolResult callEdit(const AgentContext& ctx, const std::string& args) {
    ToolCall tc;
    tc.name = "file_edit";
    tc.arguments_json = args;
    return agent::infra::ToolsManager::instance().execute(ctx, tc);
}

/// 把结果渲染成信封正文（用于验 hint）。
std::string envelopeOf(const ToolResult& r) {
    agent::infra::llm::ToolEnvelopeInput in;
    in.tool_name = "file_edit";
    in.ok = r.ok;
    in.output = r.output;
    in.error = r.error;
    in.meta = r.meta;
    agent::infra::llm::ToolEnvelopeOptions opt;
    return agent::infra::llm::buildToolEnvelope(in, opt);
}

}  // namespace

// 默认（不传 replace_all）：只改第一处，回执报 1 处。
static void testDefaultSingle(const std::filesystem::path& base, const AgentContext& ctx) {
    writeFile(base / "t.txt", "aaa\nkeep\naaa\nkeep\naaa\n");
    ToolResult r = callEdit(ctx, R"({"path":"t.txt","old_string":"aaa","new_string":"bbb"})");
    check(r.ok, "默认替换成功", r.error);
    check(contains(r.output, "edited 1 occurrence ("), "回执逐字为 edited 1 occurrence (", r.output);
    const std::string body = readFile(base / "t.txt");
    check(body == "bbb\nkeep\naaa\nkeep\naaa\n", "只改了第一处", body);
    check(metaOf(r, "matches") == "1", "meta.matches = 1", metaOf(r, "matches"));
    check(metaOf(r, "replace_all") == "false", "meta.replace_all = false", metaOf(r, "replace_all"));
}

// replace_all=true（布尔）：该文件内所有出现都改，回执报真实处数。
static void testReplaceAllBool(const std::filesystem::path& base, const AgentContext& ctx) {
    writeFile(base / "t.txt", "aaa\nkeep\naaa\nkeep\naaa\n");
    ToolResult r = callEdit(ctx,
        R"({"path":"t.txt","old_string":"aaa","new_string":"bbb","replace_all":true})");
    check(r.ok, "replace_all=true 替换成功", r.error);
    check(contains(r.output, "edited 3 occurrences ("), "回执报 3 处", r.output);
    const std::string body = readFile(base / "t.txt");
    check(body == "bbb\nkeep\nbbb\nkeep\nbbb\n", "三处全改", body);
    check(metaOf(r, "matches") == "3", "meta.matches = 3", metaOf(r, "matches"));
    check(metaOf(r, "replace_all") == "true", "meta.replace_all = true", metaOf(r, "replace_all"));
}

// replace_all 写成字符串 "true"：入口布尔归一生效（不能静默回落 false）。
static void testReplaceAllString(const std::filesystem::path& base, const AgentContext& ctx) {
    writeFile(base / "t.txt", "aaa\nkeep\naaa\nkeep\naaa\n");
    ToolResult r = callEdit(ctx,
        R"({"path":"t.txt","old_string":"aaa","new_string":"bbb","replace_all":"true"})");
    check(r.ok && contains(r.output, "edited 3 occurrences ("),
          "字符串 \"true\" 同样全改（布尔归一生效）", r.output);
    check(readFile(base / "t.txt") == "bbb\nkeep\nbbb\nkeep\nbbb\n", "字符串写法后文件全改");
}

// replace_all 写成字符串 "false"：只改第一处。
static void testReplaceAllFalseString(const std::filesystem::path& base, const AgentContext& ctx) {
    writeFile(base / "t.txt", "aaa\nkeep\naaa\nkeep\naaa\n");
    ToolResult r = callEdit(ctx,
        R"({"path":"t.txt","old_string":"aaa","new_string":"bbb","replace_all":"false"})");
    check(r.ok && contains(r.output, "edited 1 occurrence ("), "字符串 \"false\" 只改第一处", r.output);
    check(readFile(base / "t.txt") == "bbb\nkeep\naaa\nkeep\naaa\n", "字符串 false 后只改第一处");
}

// 各类报错文案与越界拦截。
static void testErrors(const std::filesystem::path& base, const AgentContext& ctx) {
    writeFile(base / "t.txt", "aaa\nkeep\naaa\nkeep\naaa\n");
    ToolResult r = callEdit(ctx, R"({"path":"t.txt","old_string":"","new_string":"x"})");
    check(!r.ok && r.error == "old_string empty", "old_string 为空 ⇒ old_string empty", r.error);

    r = callEdit(ctx, R"({"path":"t.txt","old_string":"zzz","new_string":"x"})");
    check(!r.ok && r.error == "old_string not found", "对不上 ⇒ old_string not found", r.error);
    check(readFile(base / "t.txt") == "aaa\nkeep\naaa\nkeep\naaa\n", "失败时文件没被动过");

    r = callEdit(ctx, R"({"path":"nope.txt","old_string":"a","new_string":"b"})");
    check(!r.ok && contains(r.error, "open failed"), "文件不存在 ⇒ open failed", r.error);

    r = callEdit(ctx, R"({"path":"../outside.txt","old_string":"a","new_string":"b"})");
    check(!r.ok && contains(r.error, "path escapes project_dir"), "越界路径被拦", r.error);
}

// 回执里的非空白字符数 = 改后全文的非空白字符数（中文「字数」口径）。
static void testCharCount(const std::filesystem::path& base, const AgentContext& ctx) {
    writeFile(base / "cn.txt", "中文");
    ToolResult r = callEdit(ctx, R"({"path":"cn.txt","old_string":"中","new_string":"中字"})");
    check(r.ok, "中文替换成功", r.error);
    check(contains(r.output, "3 non-space chars"), "回执非空白字符数 = 改后全文", r.output);
}

// 失败时的信封 hint：old_string not found 不能被误判成「文件不存在」。
static void testHint() {
    ToolResult r;
    r.ok = false;
    r.error = "old_string not found";
    const std::string env = envelopeOf(r);
    check(contains(env, "<hint>"), "失败信封带 hint", env);
    check(!contains(env, "文件不存在"), "hint 不误报「文件不存在」", env);
    check(contains(env, "old_string 没对上"), "hint 指向 old_string 没对上", env);

    ToolResult r2;
    r2.ok = false;
    r2.error = "open failed: /tmp/x";
    const std::string env2 = envelopeOf(r2);
    check(contains(env2, "文件不存在"), "文件真不存在时 hint 仍是「文件不存在」", env2);
}

int main() {
    const auto base = makeProject();
    const AgentContext ctx = makeCtx(base.string());

    testDefaultSingle(base, ctx);
    testReplaceAllBool(base, ctx);
    testReplaceAllString(base, ctx);
    testReplaceAllFalseString(base, ctx);
    testErrors(base, ctx);
    testCharCount(base, ctx);
    testHint();

    std::error_code ec;
    std::filesystem::remove_all(base, ec);

    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return g_fail == 0 ? 0 : 1;
}
