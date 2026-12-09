// tool_behavior.cpp —— 内置工具的行为闸门：file_read / file_write / shell / sleep。
#include "tool_test_util.h"

#include "infra/tool/toolsmanager/tool_args.h"
#include "infra/tool/toolsmanager/tool_registry.h"
#include "infra/tool/toolsmanager/tools_manager.h"
#include "support/json_mini.h"

#include <chrono>
#include <filesystem>
#include <string>

namespace {

using builtin_tools_test::check;
using builtin_tools_test::contains;
using builtin_tools_test::makeCall;
using builtin_tools_test::makeCtx;
using builtin_tools_test::metaOf;
using builtin_tools_test::readFileBytes;
using builtin_tools_test::writeFileBytes;

agent::infra::ToolsManager& mgr() {
    return agent::infra::ToolsManager::instance();
}

/// 按名调用一个内置工具（走真实分发路径）。
agent::infra::ToolResult callTool(const agent::infra::AgentContext& ctx, const std::string& name,
                                  const std::string& args) {
    return mgr().call(ctx, name, makeCall(name, args));
}

/// file_read：读一个存在的文件，回执头与 meta 都要写清窗口。
void testFileReadBasic(const agent::infra::AgentContext& ctx) {
    const std::string body = "line one\nline two\n";
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "notes.txt", body);
    const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"notes.txt\"}");
    check(r.ok, "file_read 读存在文件成功", r.error);
    check(contains(r.output, "[file_read] path=notes.txt"), "回执头写清 path", r.output.substr(0, 120));
    check(contains(r.output, "offset=0"), "回执头写清 offset", r.output.substr(0, 120));
    check(contains(r.output, "total_bytes=18"), "回执头写清总字节", r.output.substr(0, 120));
    check(contains(r.output, "mode=lines"), "整行读取标记 mode=lines", r.output.substr(0, 120));
    check(contains(r.output, "line one"), "正文是文件内容", r.output);
    check(metaOf(r, "bytes") == "18", "meta 给出总字节", metaOf(r, "bytes"));
    check(metaOf(r, "offset") == "0", "meta 给出 offset", metaOf(r, "offset"));
    check(metaOf(r, "mode") == "lines", "meta 给出 mode", metaOf(r, "mode"));
}

/// file_read：分段读 + offset 越界回落 + limit 的 40KB 下限。
void testFileReadPaging(const agent::infra::AgentContext& ctx) {
    const std::string body = "line one\nline two\n";
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "paging.txt", body);
    const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"paging.txt\",\"offset\":5}");
    check(r.ok, "file_read 分段读成功", r.error);
    check(metaOf(r, "offset") == "5", "分段读从指定 offset 开始", metaOf(r, "offset"));
    check(contains(r.output, "ne two"), "正文是 offset 之后的内容", r.output);
    const agent::infra::ToolResult big = callTool(ctx, "file_read", "{\"path\":\"paging.txt\",\"offset\":9999}");
    check(big.ok, "offset 超出末尾仍成功", big.error);
    check(metaOf(big, "offset") == "0", "offset 越界回落 0", metaOf(big, "offset"));
    const agent::infra::ToolResult lim = callTool(ctx, "file_read", "{\"path\":\"paging.txt\",\"limit\":10}");
    check(metaOf(lim, "limit") == "40960", "limit 小于 40KB 抬到 40KB", metaOf(lim, "limit"));
}

/// file_read：大上下文下模型给的 limit 生效（不被默认夹掉）。
void testFileReadLimitHonored(const agent::infra::AgentContext& base_ctx) {
    agent::infra::AgentContext ctx = base_ctx;
    ctx.llm.context_window = 1048576;
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "limit.txt", "abc\n");
    const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"limit.txt\",\"limit\":100000}");
    check(metaOf(r, "limit") == "100000", "大上下文下模型的 limit 生效", metaOf(r, "limit"));
    const agent::infra::ToolResult over = callTool(ctx, "file_read", "{\"path\":\"limit.txt\",\"limit\":999999}");
    check(metaOf(over, "limit") == "203889", "超范围的 limit 被夹到默认上限", metaOf(over, "limit"));
}

/// file_read：超长文件给出真实的下一段起点。
void testFileReadNextOffset(const agent::infra::AgentContext& ctx) {
    std::string body;
    for (int i = 0; i < 2000; ++i) body += std::string(50, 'x') + "\n";
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "big.txt", body);
    const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"big.txt\"}");
    check(r.ok, "超长文件读成功", r.error);
    check(metaOf(r, "next_offset") != "0", "给出真实的下一段起点", metaOf(r, "next_offset"));
    check(contains(r.output, "继续读请把 offset 设为"), "回执提示怎么继续读", r.output.substr(0, 200));
    const long long shown = std::atoll(metaOf(r, "shown").c_str());
    check(shown >= 40960 && shown <= 40960 * 12 / 10,
          "本次取满一个窗口（整行补齐可略超上限，容差 20%）", metaOf(r, "shown"));
}

/// file_read：越界路径 / 不存在 / 空文件 / 中文整行。
void testFileReadEdges(const agent::infra::AgentContext& ctx) {
    const agent::infra::ToolResult esc = callTool(ctx, "file_read", "{\"path\":\"../outside.txt\"}");
    check(!esc.ok && contains(esc.error, "escapes"), "越出项目目录的路径被拒绝", esc.error);
    const agent::infra::ToolResult miss = callTool(ctx, "file_read", "{\"path\":\"no_such.txt\"}");
    check(!miss.ok && contains(miss.error, "open failed"), "文件不存在报 open failed", miss.error);
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "empty.txt", "");
    const agent::infra::ToolResult emp = callTool(ctx, "file_read", "{\"path\":\"empty.txt\"}");
    check(emp.ok, "空文件读成功", emp.error);
    check(metaOf(emp, "bytes") == "0", "空文件总字节为 0", metaOf(emp, "bytes"));
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "cn.txt", "你好\n世界\n");
    const agent::infra::ToolResult cn = callTool(ctx, "file_read", "{\"path\":\"cn.txt\"}");
    check(cn.ok && contains(cn.output, "你好"), "中文正常读出", cn.output);
    check(metaOf(cn, "mode") == "lines", "中文按整行读", metaOf(cn, "mode"));
}

/// file_write：写入 + 回执字数 + 落盘字节一致。
void testFileWriteBasic(const agent::infra::AgentContext& ctx) {
    const agent::infra::ToolResult r = callTool(ctx, "file_write",
        "{\"path\":\"out.txt\",\"content\":\"你好世界\"}");
    check(r.ok, "file_write 写成功", r.error);
    check(r.output == "wrote 12 bytes, 4 chars (4 non-space)", "回执报字节/字符/非空白字符数", r.output);
    check(metaOf(r, "bytes") == "12", "meta 给出字节数", metaOf(r, "bytes"));
    check(metaOf(r, "chars") == "4", "meta 给出字符数", metaOf(r, "chars"));
    const std::string on_disk = readFileBytes(std::filesystem::path(ctx.project_dir) / "out.txt");
    check(on_disk == "你好世界", "落盘内容与传入一致", on_disk);
}

/// file_write：父目录自动建 / 覆盖写 / 越界拦截 / 空内容。
void testFileWriteEdges(const agent::infra::AgentContext& ctx) {
    const agent::infra::ToolResult r = callTool(ctx, "file_write",
        "{\"path\":\"sub/deep/new.txt\",\"content\":\"x\"}");
    check(r.ok, "父目录不存在时自动创建", r.error);
    check(std::filesystem::exists(std::filesystem::path(ctx.project_dir) / "sub" / "deep" / "new.txt"),
          "文件真的落盘了");
    const agent::infra::ToolResult over = callTool(ctx, "file_write",
        "{\"path\":\"sub/deep/new.txt\",\"content\":\"yyy\"}");
    check(over.ok, "覆盖写成功", over.error);
    check(readFileBytes(std::filesystem::path(ctx.project_dir) / "sub" / "deep" / "new.txt") == "yyy",
          "覆盖写是截断写（不留旧内容尾巴）");
    const agent::infra::ToolResult esc = callTool(ctx, "file_write",
        "{\"path\":\"../outside.txt\",\"content\":\"x\"}");
    check(!esc.ok && contains(esc.error, "escapes"), "越出项目目录的写入被拒绝", esc.error);
    const agent::infra::ToolResult emp = callTool(ctx, "file_write",
        "{\"path\":\"blank.txt\",\"content\":\"\"}");
    check(emp.ok, "空内容写入成功", emp.error);
    check(emp.output == "wrote 0 bytes, 0 chars (0 non-space)", "空内容的回执", emp.output);
}

/// file_write：缺 content 时的既有宽松行为（当前按空串处理 ⇒ 写成空文件）。
void testFileWriteMissingContent(const agent::infra::AgentContext& ctx) {
    const agent::infra::ToolResult r = callTool(ctx, "file_write", "{\"path\":\"nocontent.txt\"}");
    check(r.ok, "缺 content 当前不报错（既有宽松行为）", r.error);
    check(readFileBytes(std::filesystem::path(ctx.project_dir) / "nocontent.txt").empty(),
          "缺 content 当前写成空文件（已知宽松点，已记录）");
}

/// shell：正常执行 + 回执带退出码。
void testShellOk(const agent::infra::AgentContext& ctx) {
    const agent::infra::ToolResult r = callTool(ctx, "shell", "{\"cmd\":\"echo hello_memoc\"}");
    check(r.ok, "shell 执行成功", r.error);
    check(contains(r.output, "hello_memoc"), "shell 回显了输出", r.output);
    check(metaOf(r, "exit_code") == "0", "meta 给出退出码", metaOf(r, "exit_code"));
}

/// shell：四态判定（成功 / 没匹配到 / 命令不存在 / 真失败）。
void testShellExitStates(const agent::infra::AgentContext& base_ctx) {
    agent::infra::AgentContext ctx = base_ctx;
    ctx.shell_no_result_commands = {"findstr"};
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "hit.txt", "abc\n");
    const agent::infra::ToolResult miss = callTool(ctx, "shell", "{\"cmd\":\"findstr zzz hit.txt\"}");
    check(miss.ok, "白名单命令没匹配到 ⇒ 不算失败", miss.error);
    check(contains(miss.output, "没有匹配到任何结果"), "回执说明「没匹配到」", miss.output);
    const agent::infra::ToolResult nf = callTool(ctx, "shell", "{\"cmd\":\"no_such_cmd_zzz_987\"}");
    check(!nf.ok && contains(nf.error, "命令不存在"), "命令不存在有专门提示", nf.error);
    const agent::infra::ToolResult bad = callTool(ctx, "shell", "{\"cmd\":\"exit 1\"}");
    check(!bad.ok && bad.error == "exit=1", "真失败报原始退出码", bad.error);
    const agent::infra::ToolResult empty = callTool(ctx, "shell", "{}");
    check(!empty.ok && empty.error == "cmd empty", "缺 cmd 报缺参", empty.error);
}

/// shell：超时会终止该命令及其子进程。
void testShellTimeout(const agent::infra::AgentContext& ctx) {
    const agent::infra::ToolResult r = callTool(ctx, "shell",
        "{\"cmd\":\"ping -n 10 127.0.0.1\",\"timeout_ms\":600}");
    check(!r.ok, "超时判失败", r.output);
    check(contains(r.error, "命令超时"), "回执说明超时", r.error);
    check(metaOf(r, "timed_out") == "true", "meta 标记超时", metaOf(r, "timed_out"));
}

/// sleep：正常等待 / 负数当 0 / 上限 60 秒。
void testSleep(const agent::infra::AgentContext& ctx) {
    const auto t0 = std::chrono::steady_clock::now();
    const agent::infra::ToolResult r = callTool(ctx, "sleep", "{\"seconds\":0.3}");
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    check(r.ok, "sleep 成功", r.error);
    check(contains(r.output, "slept"), "回执说明睡了多久", r.output);
    check(ms >= 250, "确实等了这么久", "ms=" + std::to_string(ms));
    const agent::infra::ToolResult neg = callTool(ctx, "sleep", "{\"seconds\":-5}");
    check(neg.ok && contains(neg.output, "slept 0.000000s"), "负数当 0 秒", neg.output);
}

/// 入口归一：数字字符串参数在按名分发路径上也要生效（两条入口同一口径）。
void testArgNormalizeOnDispatch(const agent::infra::AgentContext& ctx) {
    writeFileBytes(std::filesystem::path(ctx.project_dir) / "norm.txt", "line one\nline two\n");
    const agent::infra::ToolResult r = callTool(ctx, "file_read",
        "{\"path\":\"norm.txt\",\"offset\":\"5\"}");
    check(r.ok, "数字字符串参数没被入口拒掉", r.error);
    check(metaOf(r, "offset") == "5", "数字字符串 offset 真的生效", metaOf(r, "offset"));
    const agent::infra::ToolResult bad = callTool(ctx, "file_read",
        "{\"path\":\"norm.txt\",\"offset\":\"abc\"}");
    check(!bad.ok && contains(bad.error, "[bad_param]"), "认不出的数值参数被拒", bad.error);
}

/// 入口归一：schema 驱动（直接验归一函数对 file_read 的 schema 生效）。
void testSchemaNormalize() {
    agent::infra::tool_registry::Entry e;
    agent::infra::tool_registry::find("file_read", &e);
    check(!e.def.parameters_json.empty(), "file_read 注册表里有参数 schema",
          e.def.parameters_json.substr(0, 80));
    json_mini::Value args = json_mini::parse("{\"path\":\"x\",\"offset\":\"5\"}");
    const std::string err =
        agent::infra::tool_args::normalizeNumericArgs("file_read", e.def.parameters_json, &args);
    check(err.empty(), "数字字符串归一不报错", err);
    const json_mini::Value* v = args.get("offset");
    check(v && v->type == json_mini::Value::Number && v->num == 5,
          "offset 被转成数字 5", v ? json_mini::dump(*v) : "(null)");
    const std::string normed = json_mini::dump(args);
    check(normed.find("\"offset\":5") != std::string::npos, "归一后的 JSON 里 offset 是数字", normed);
}

}  // namespace

namespace builtin_tools_test {

/// 跑「内置工具行为」这一组。
void runBehaviorSuite() {
    const std::filesystem::path base = makeProject("behavior");
    const agent::infra::AgentContext ctx = makeCtx(base.string());
    testFileReadBasic(ctx);
    testFileReadPaging(ctx);
    testFileReadLimitHonored(ctx);
    testFileReadNextOffset(ctx);
    testFileReadEdges(ctx);
    testFileWriteBasic(ctx);
    testFileWriteEdges(ctx);
    testFileWriteMissingContent(ctx);
    testShellOk(ctx);
    testShellExitStates(ctx);
    testShellTimeout(ctx);
    testSleep(ctx);
    testSchemaNormalize();
    testArgNormalizeOnDispatch(ctx);
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
}

}  // namespace builtin_tools_test
