// builtin/grep_read/grep_read.cpp —— grep_read 的定义与执行：凭短码把 grep_search 的结果分段读回。
#include "infra/tool/builtin/grep_read/grep_read.h"

#include "infra/tool/builtin/grep_search/grep_cache.h"

#include "../../../../../utils/support/ctx_limit.h"
#include "../../../../../utils/support/json_mini.h"

#include <algorithm>
#include <string>

namespace agent::infra::builtin::grep_read {

namespace {

constexpr const char* kToolName = "grep_read";

/// grep_read 的回执头：写清本次窗口与下一段的**真实**起点。
std::string readHeader(const std::string& cache_id, long long offset, long long limit,
                        long long total, long long shown, std::size_t next_offset,
                        bool whole_line) {
    std::string h = "[grep_read] cache_id=" + cache_id +
                    " offset=" + std::to_string(offset) +
                    " limit=" + std::to_string(limit) +
                    " total_bytes=" + std::to_string(total) +
                    " shown_bytes=" + std::to_string(shown) +
                    " next_offset=" + std::to_string(next_offset) +
                    " mode=" + (whole_line ? "lines" : "bytes") + "\n";
    if (total > 0 && (long long)next_offset < total) {
        h += "（本次只取了这一段；继续读请把 offset 设为 " + std::to_string(next_offset) + "。）\n";
    }
    return h;
}

/// 读回缓存的一段：凭短码 + 字节偏移 + 字节数（按整行读，末行读完整）。
ToolResult readSegment(const AgentContext& ctx, const json_mini::Value& args) {
    ToolResult r;
    const json_mini::Value* v_id = args.get("cache_id");
    const std::string cache_id = v_id ? v_id->asString() : std::string();
    if (cache_id.empty()) {
        r.ok = false;
        r.error = "[missing_param] grep_read 需要 cache_id（grep_search 超限时给的短码）。";
        return r;
    }
    const json_mini::Value* v_off = args.get("offset");
    const long long offset = v_off ? (long long)v_off->asNumber(0) : 0;
    const long long cap = memoc::util::toolOutputLimitBytes(ctx.llm.context_window);
    const json_mini::Value* v_lim = args.get("limit");
    const long long want = v_lim ? (long long)v_lim->asNumber(0) : 0;
    long long limit = want > 0 ? std::min(want, cap) : cap;
    if (limit < memoc::util::kMinToolOutputBytes) limit = memoc::util::kMinToolOutputBytes;
    const std::string dir = builtin::grep_cache::cacheDir(ctx.project_dir);
    std::string content;
    std::size_t next_offset = 0;
    bool whole_line = false;
    std::string err;
    const long long tol = memoc::util::lineSnapToleranceBytes(limit);
    if (!builtin::grep_cache::read(dir, cache_id, offset, limit, tol, &content, &next_offset,
                                   &whole_line, &err)) {
        r.ok = false;
        r.error = "[grep_cache_miss] " + err;
        return r;
    }
    const long long total = builtin::grep_cache::totalBytes(dir, cache_id);
    r.ok = true;
    r.output = readHeader(cache_id, offset, limit, total, (long long)content.size(), next_offset,
                          whole_line) + content;
    r.meta.emplace_back("cache_id", cache_id);
    r.meta.emplace_back("offset", std::to_string(offset));
    r.meta.emplace_back("limit", std::to_string(limit));
    r.meta.emplace_back("next_offset", std::to_string(next_offset));
    r.meta.emplace_back("mode", whole_line ? "lines" : "bytes");
    if (total >= 0) r.meta.emplace_back("total_bytes", std::to_string(total));
    return r;
}

}  // namespace

std::vector<ToolDef> defs() {
    return {
        {"grep_read",
         "读取 grep_search 缓存里的一段（结果超过上限时才会产生缓存）。"
         "参数：cache_id（grep_search 给的短码）、offset（起始字节偏移，默认 0）、"
         "limit（本次取多少字节；小于 40KB 的一律按 40KB 读）。"
         "按**整行**读取：窗口末行读完整，不切半行；整行超出上限 20% 才退回按字节截断。"
         "返回首行是本次读取的窗口信息（cache_id / offset / limit / total_bytes / shown_bytes / mode），"
         "随后是正文片段；翻页用首行给出的真实起点（next_offset）。缓存超过 1 天会被自动清理。",
         R"({"type":"object","properties":{)"
         R"("cache_id":{"type":"string","description":"grep_search 返回的缓存短码（如 a1b2c3d4）"},)"
         R"("offset":{"type":"integer","description":"起始字节偏移（默认 0 = 从头读）","default":0},)"
         R"("limit":{"type":"integer","description":"本次取多少字节（小于 40KB 一律按 40KB 读）"})"
         R"(},"required":["cache_id"]})",
         "cache_id"},
    };
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != kToolName) {
        ToolResult r;
        r.ok = false;
        r.error = "unknown builtin: " + tc.name;
        return r;
    }
    json_mini::Value args;
    try {
        args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json);
    } catch (const std::exception& ex) {
        ToolResult r;
        r.ok = false;
        r.error = std::string("[bad_arguments] 工具参数不是合法 JSON：") + ex.what();
        return r;
    }
    return readSegment(ctx, args);
}

}  // namespace agent::infra::builtin::grep_read
