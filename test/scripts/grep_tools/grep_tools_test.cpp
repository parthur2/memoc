// grep_tools_test.cpp —— 内置内容检索工具 grep_search / grep_read 的回归测试。
// 覆盖:注册 / 命中与相对路径 / literal / include / 翻页 / 上下文 / 越权与缺参 / 非法正则 /
//       filter_ignored / exclude / 超限落缓存 + 读回 / 引擎侧数值留痕（入口归一见 tool_args_test）。
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"
#include "infra/tool/builtin/grep_read/grep_read.h"
#include "infra/tool/builtin/grep_search/grep_search.h"
#include "infra/tool/toolsmanager/tools_manager.h"
#include "support/json_mini.h"

using agent::infra::AgentContext;
using agent::infra::ToolCall;
using agent::infra::ToolDef;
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

/// 造一个临时项目目录（若干带内容的文件 + .gitignore + .git 目录）。
/// 🔴 ignore crate 的 require_git 默认 true ⇒ 没有 .git 目录时 .gitignore 根本不生效。
std::filesystem::path makeProject() {
    auto base = std::filesystem::temp_directory_path() / "memoc_grep_tools_test";
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base / "src", ec);
    std::filesystem::create_directories(base / ".git", ec);
    std::ofstream(base / "src" / "main.rs") << "fn main() {\n    let needle = 1;\n}\n";
    std::ofstream(base / "src" / "util.rs") << "// nothing here\n";
    std::ofstream(base / "README.md") << "needle in markdown\n";
    // 被 .gitignore 忽略的文件（默认应当搜不到）
    std::ofstream(base / "ignored.txt") << "needle in ignored file\n";
    std::ofstream(base / ".gitignore") << "ignored.txt\n";
    return base;
}

/// 用给定参数调用 grep_search。
ToolResult callGrep(const AgentContext& ctx, const std::string& args_json) {
    ToolCall tc;
    tc.name = "grep_search";
    tc.arguments_json = args_json;
    return agent::infra::builtin::grep_search::run(ctx, tc);
}

/// 用给定参数调用 grep_read。
ToolResult callGrepRead(const AgentContext& ctx, const std::string& args_json) {
    ToolCall tc;
    tc.name = "grep_read";
    tc.arguments_json = args_json;
    return agent::infra::builtin::grep_read::run(ctx, tc);
}

/// 造一个只带项目目录的上下文。
AgentContext makeCtx(const std::string& project_dir) {
    AgentContext ctx;
    ctx.session_id = "grep_test";
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    ctx.project_dir = project_dir;
    return ctx;
}

/// 从「已落缓存」的提示文本里抠出 cache_id。
std::string cacheIdOf(const std::string& out) {
    const std::size_t p = out.find("cache_id=");
    if (p == std::string::npos) return std::string();
    const std::size_t b = p + 9;
    const std::size_t e = out.find_first_of("\r\n", b);
    return out.substr(b, e == std::string::npos ? std::string::npos : e - b);
}

/// 取 meta 里的键值（没有则空串）。
std::string metaOf(const ToolResult& r, const std::string& key) {
    for (const auto& kv : r.meta) {
        if (kv.first == key) return kv.second;
    }
    return std::string();
}

}  // namespace
// 工具注册：两个工具各自一个模块，各返回 1 条定义，且都在 builtin 基线里。
static void testRegistration() {
    bool found_def = false;
    bool found_read = false;
    for (const auto& t : agent::infra::builtinToolBaseline()) {
        if (t.name == "grep_search") found_def = true;
        if (t.name == "grep_read") found_read = true;
    }
    check(found_def, "grep_search 已注册进 builtin 工具基线");
    check(found_read, "grep_read 已注册进 builtin 工具基线");

    const auto defs = agent::infra::builtin::grep_search::defs();
    const auto read_defs = agent::infra::builtin::grep_read::defs();
    check(defs.size() == 1, "grep_search 模块返回 1 条定义",
          "size=" + std::to_string(defs.size()));
    check(read_defs.size() == 1, "grep_read 模块返回 1 条定义",
          "size=" + std::to_string(read_defs.size()));
    if (defs.empty() || read_defs.empty()) return;
    check(defs[0].name == "grep_search", "工具名是 grep_search", defs[0].name);
    check(read_defs[0].name == "grep_read", "另一个模块的工具名是 grep_read", read_defs[0].name);
    check(defs[0].description.size() > 80, "工具说明足够长（策略闸门要求）",
          "len=" + std::to_string(defs[0].description.size()));
}

// 两个工具的参数 schema：合法 JSON 且字段齐全。
static void testSchema() {
    const auto defs = agent::infra::builtin::grep_search::defs();
    const auto read_defs = agent::infra::builtin::grep_read::defs();
    if (defs.empty() || read_defs.empty()) return;
    check(contains(defs[0].parameters_json, "\"pattern\""), "参数 schema 含 pattern");
    bool schema_ok = false;
    std::string schema_err;
    try {
        json_mini::Value v = json_mini::parse(defs[0].parameters_json);
        const json_mini::Value* props = v.get("properties");
        const json_mini::Value* req = v.get("required");
        schema_ok = v.isObject() && props && props->isObject() && req && req->isArray();
        if (schema_ok) {
            for (const char* key : {"pattern", "path", "max_matches", "offset",
                                    "case_sensitive", "literal", "context", "include",
                                    "filter_ignored", "exclude"}) {
                if (!props->get(key)) { schema_ok = false; schema_err = key; break; }
            }
        }
    } catch (const std::exception& e) {
        schema_err = e.what();
    }
    check(schema_ok, "参数 schema 是合法 JSON 且字段齐全",
          schema_err.empty() ? "" : schema_err);
    bool read_schema_ok = false;
    try {
        json_mini::Value v = json_mini::parse(read_defs[0].parameters_json);
        const json_mini::Value* props = v.get("properties");
        read_schema_ok = props && props->get("cache_id") && props->get("offset") &&
                         props->get("limit");
    } catch (const std::exception&) {
        read_schema_ok = false;
    }
    check(read_schema_ok, "grep_read 的 schema 含 cache_id / offset / limit");
}

// 检索行为：命中/正则/literal/include/翻页/上下文/越权/缺参/非法正则/路径不存在。
static void testSearch(const AgentContext& ctx) {
    check(agent::infra::builtin::grep_search::available(), "引擎 DLL 已加载");

    ToolResult r = callGrep(ctx, "{\"pattern\":\"needle\"}");
    check(r.ok, "检索成功", r.error);
    check(contains(r.output, "匹配 2 处"), "命中 2 处", r.output);
    check(contains(r.output, "src/main.rs:2:"), "命中行路径相对搜索根", r.output);
    check(contains(r.output, "README.md:1:"), "第二个文件也命中", r.output);

    r = callGrep(ctx, "{\"pattern\":\"n.edle\"}");
    check(r.ok && contains(r.output, "匹配 2 处"), "默认按正则解释（n.edle 命中 needle）", r.output);

    r = callGrep(ctx, "{\"pattern\":\"n.edle\",\"literal\":true}");
    check(r.ok && contains(r.output, "匹配 0 处"), "literal=true 时按字面量搜", r.output);

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"include\":\"*.md\"}");
    check(r.ok && contains(r.output, "README.md") && !contains(r.output, "src/main.rs"),
          "include 收窄候选文件", r.output);

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"offset\":1,\"max_matches\":1}");
    check(r.ok && contains(r.output, "匹配 1 处"), "offset 翻页返回 1 条", r.output);
    check(r.ok && !contains(r.output, "README.md"), "翻页跳过前一条命中", r.output);

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"context\":1}");
    check(r.ok && contains(r.output, "上下文"), "context 带出上下文行", r.output);
    check(r.ok && contains(r.output, "-"), "上下文行用 '-' 分隔（grep 惯例）", r.output);

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"path\":\"..\"}");
    check(!r.ok && contains(r.error, "escapes"), "越出项目目录的路径被拒绝", r.error);

    r = callGrep(ctx, "{}");
    check(!r.ok && contains(r.error, "[missing_param]"), "缺 pattern 报缺参", r.error);

    r = callGrep(ctx, "{\"pattern\":\"[\"}");
    check(!r.ok && contains(r.error, "[invalid_pattern]"), "非法正则报错可执行", r.error);

    r = callGrep(ctx, "{\"pattern\":\"x\",\"path\":\"no_such_dir_here\"}");
    check(!r.ok && contains(r.error, "[file_not_found]"), "路径不存在有专门标记", r.error);
}

// filter_ignored（默认过滤 .gitignore 内容与二进制）/ exclude（额外排除路径或文件）。
static void testFilterAndExclude(const AgentContext& ctx) {
    ToolResult r = callGrep(ctx, "{\"pattern\":\"needle\"}");
    check(r.ok && !contains(r.output, "ignored.txt"),
          "默认过滤 .gitignore 命中的内容", r.output);

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"filter_ignored\":false}");
    check(r.ok && contains(r.output, "ignored.txt"),
          "filter_ignored=false 时连被忽略的内容一起搜", r.output);

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"exclude\":\"src\"}");
    check(r.ok && !contains(r.output, "src/main.rs") && contains(r.output, "README.md"),
          "exclude 排除指定目录（该目录下的文件不再命中）", r.output);

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"exclude\":[\"README.md\"]}");
    check(r.ok && !contains(r.output, "README.md") && contains(r.output, "src/main.rs"),
          "exclude 支持数组写法", r.output);
}

// 超限落缓存：结果超过上限（40KB 下限）时改写成「凭短码去读」的指引。
// 返回：本次落缓存的短码（空串 = 没落缓存）。
static std::string testCacheGate(const AgentContext& base_ctx) {
    AgentContext ctx = base_ctx;
    ctx.llm.context_window = 131072;
    // 造 200 行长命中（每行约 320 字节 ⇒ 结果约 64KB）⇒ 必然超过 40KB 上限。
    const std::filesystem::path big = std::filesystem::path(ctx.project_dir) / "big.txt";
    {
        std::ofstream f(big, std::ios::binary);
        for (int i = 0; i < 200; ++i) {
            f << i << ":needle " << std::string(300, 'x') << "\n";
        }
    }
    ToolResult r = callGrep(ctx, "{\"pattern\":\"needle\",\"max_matches\":1000}");
    check(r.ok, "超限时检索本身仍成功", r.error);
    check(contains(r.output, "cache_id="), "超限结果给出 cache_id", r.output.substr(0, 200));
    check(contains(r.output, "grep_read"), "超限结果告知 grep_read 的取用方法",
          r.output.substr(0, 300));
    check(contains(r.output, "limit_bytes=40960"), "超限提示写清本次上限（40KB 下限）",
          r.output.substr(0, 200));
    const std::string cid = cacheIdOf(r.output);
    check(cid.size() == 8, "cache_id 是 8 位短码", cid);
    return cid;
}

// grep_read 读回缓存：40KB 下限 + 整行读取 + 真实 next_offset。
static void testCacheRead(const AgentContext& base_ctx, const std::string& cid) {
    AgentContext ctx = base_ctx;
    ctx.llm.context_window = 131072;
    ToolResult rd = callGrepRead(ctx, "{\"cache_id\":\"" + cid + "\",\"offset\":0,\"limit\":60}");
    check(rd.ok, "grep_read 读回缓存", rd.error);
    check(contains(rd.output, "cache_id=" + cid), "回执头写清 cache_id", rd.output.substr(0, 160));
    check(contains(rd.output, "offset=0"), "回执头写清 offset", rd.output.substr(0, 160));
    check(contains(rd.output, "limit=40960"), "limit 小于 40KB 时抬到 40KB 下限",
          rd.output.substr(0, 160));
    check(contains(rd.output, "needle"), "读回的内容里有原始命中", rd.output.substr(0, 400));
    check(contains(rd.output, "mode=lines"), "按整行读取（末行读完整）", rd.output.substr(0, 160));
    const std::string nxt = metaOf(rd, "next_offset");
    check(!nxt.empty() && nxt != "0", "回执给出下一段的真实起点", nxt);
    check(contains(rd.output, "next_offset=" + nxt), "回执头写清 next_offset",
          rd.output.substr(0, 200));

    ToolResult rd2 = callGrepRead(ctx, "{\"cache_id\":\"" + cid + "\",\"offset\":" + nxt +
                                               ",\"limit\":60}");
    check(rd2.ok && !contains(rd2.output, "匹配"), "按 next offset 续读读到的是后半段",
          rd2.output.substr(0, 200));

    ToolResult miss = callGrepRead(ctx, "{\"cache_id\":\"deadbeef\",\"offset\":0,\"limit\":32}");
    check(!miss.ok && contains(miss.error, "缓存不存在"), "不存在的短码报「缓存不存在」", miss.error);

    ToolResult noid = callGrepRead(ctx, "{}");
    check(!noid.ok && contains(noid.error, "cache_id"), "缺 cache_id 报缺参", noid.error);

}

// 引擎侧兜底：参数没生效时必须留痕（认不出 / 被夹到上下限）。
static void testNumericArgs(const AgentContext& ctx) {
    ToolResult r = callGrep(ctx, "{\"pattern\":\"needle\",\"max_matches\":\"abc\"}");
    check(r.ok && contains(r.output, "不是数字"), "认不出的数值参数有留痕",
          r.output.substr(0, 300));

    r = callGrep(ctx, "{\"pattern\":\"needle\",\"max_matches\":5000}");
    check(r.ok && contains(r.output, "已按 1000 执行"), "超范围的数值参数有留痕",
          r.output.substr(0, 300));
}

// 缓存落位 + 缓存目录自我排除（下次 grep 不许把上次的检索结果本身当命中）。
static void testCacheSelfExclude(const AgentContext& base_ctx, const std::string& cid) {
    const std::filesystem::path body =
        std::filesystem::path(base_ctx.project_dir) / "memoc" / "tmp" / "tools" / "grep_search" /
        (cid + ".txt");
    check(std::filesystem::exists(body), "缓存文件落在 memoc/tmp/tools/grep_search/", body.string());
    // 用 1M 上下文（上限 203KB）⇒ 结果不超限，直接返回正文，可以看出有没有搜到缓存文件。
    AgentContext wide = base_ctx;
    wide.llm.context_window = 1048576;
    ToolResult again = callGrep(wide, "{\"pattern\":\"needle\",\"max_matches\":1000}");
    check(again.ok && !contains(again.output, cid),
          "缓存目录被自我排除（下次 grep 搜不到缓存文件）", again.output.substr(0, 300));
}

int main() {
    const auto base = makeProject();
    const std::string root = base.string();
    const AgentContext ctx = makeCtx(root);

    testRegistration();
    testSearch(ctx);
    testFilterAndExclude(ctx);
    testNumericArgs(ctx);
    const std::string cid = testCacheGate(ctx);
    testCacheRead(ctx, cid);
    testCacheSelfExclude(ctx, cid);

    std::error_code ec;
    std::filesystem::remove_all(base, ec);

    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "HAS FAILURE");
    return g_fail == 0 ? 0 : 1;
}