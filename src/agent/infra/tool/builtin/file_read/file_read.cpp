// builtin/file_read/file_read.cpp —— file_read 的定义与执行：按窗口读文件，回执下一段真实起点。
#include "infra/tool/builtin/file_read/file_read.h"

#include "infra/tool/builtin/file_read/file_kind.h"

#include "../../../../../utils/support/ctx_limit.h"
#include "../../../../../utils/support/json_mini.h"
#include "../../../../../utils/support/path_util.h"
#include "../../../../../utils/support/text_util.h"

#include <fstream>
#include <sstream>
#include <string>

namespace agent::infra::builtin::file_read {

namespace {

// 本次取用的字节上限：模型给的 limit 只能比默认更小，但下限 40KB。
long long readLimit(long long limit, const AgentContext& ctx) {
    const long long def = memoc::util::toolOutputLimitBytes(ctx.llm.context_window);
    long long want = limit > 0 ? limit : def;
    if (want > def) want = def;
    if (want < memoc::util::kMinToolOutputBytes) want = memoc::util::kMinToolOutputBytes;
    if (ctx.read_max_chars > 0 && want > (long long)ctx.read_max_chars) {
        want = (long long)ctx.read_max_chars;
    }
    return want;
}

// 回执头：写清 offset / limit / 总长 / 本次取了多少 / 是否整行 / 下一段真实起点 / 文件类型。
std::string readHeader(const std::string& path, size_t offset, long long limit, long long total,
                       long long shown, bool whole_line, size_t next_offset,
                       const std::string& type_label) {
    std::string h = "[file_read] path=" + path +
                    " offset=" + std::to_string(offset) +
                    " limit=" + std::to_string(limit) +
                    " total_bytes=" + std::to_string(total) +
                    " shown_bytes=" + std::to_string(shown) +
                    " type=" + (type_label.empty() ? "text" : type_label) +
                    " mode=" + (whole_line ? "lines" : "bytes") + "\n";
    if (next_offset < (size_t)total) {
        h += "（本次只取了这一段；继续读请把 offset 设为 " + std::to_string(next_offset) + "。）\n";
    }
    return h;
}

// 二进制 / 图片：读不了，直接说清「是什么、多大、怎么办」。
std::string unreadableText(const FileInfo& info) {
    std::string msg = info.kind == FileKind::Image
                          ? "[file_read] 图片文件（" + info.detail + "），像素内容不能当文本读。"
                          : "[file_read] 二进制文件";
    msg += " 大小 " + std::to_string(info.bytes) + " 字节。\n";
    msg += "改用专门手段处理：用 file_dir 看它的大小与位置；用 grep_search 在项目里搜它的引用；"
           "确实需要它的内容时，用 shell 调命令行工具（解包 / 转码 / 抽文本）再读结果。\n";
    return msg;
}

// 取文件内容的一段：路径越界/打不开则报错；内容按 UTF-8 字符边界切片、按整行读。
ToolResult readSegment(const AgentContext& ctx, const std::string& path_in, long long offset,
                       long long limit) {
    ToolResult r;
    std::string abs;
    if (!memoc::util::resolveUnderRoot(path_in, ctx.project_dir, &abs, &r.error)) {
        r.ok = false;
        return r;
    }
    std::ifstream f(memoc::util::utf8Path(abs), std::ios::binary);
    if (!f) {
        r.error = "open failed: " + abs;
        r.ok = false;
        return r;
    }
    const FileInfo info = inspectFile(abs);
    if (info.kind == FileKind::Binary || info.kind == FileKind::Image) {
        r.ok = false;
        r.error = unreadableText(info);
        r.meta.emplace_back("type", info.label);
        r.meta.emplace_back("bytes", std::to_string(info.bytes));
        return r;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    r.output = memoc::util::bytesToUtf8(ss.str());
    const size_t full_bytes = r.output.size();
    const long long cap = readLimit(limit, ctx);
    const size_t start = (offset > 0 && (size_t)offset < full_bytes) ? (size_t)offset : 0;
    const long long tol = memoc::util::lineSnapToleranceBytes(cap);
    const memoc::util::LineSlice sl = memoc::util::sliceByLines(r.output, start, (size_t)cap,
                                                                 (size_t)tol);
    const std::string body = sl.text;
    r.output = readHeader(path_in, sl.start, cap, (long long)full_bytes, (long long)body.size(),
                          sl.whole_line, sl.next, info.label) + body;
    r.meta.emplace_back("bytes", std::to_string(full_bytes));
    r.meta.emplace_back("offset", std::to_string(sl.start));
    r.meta.emplace_back("limit", std::to_string(cap));
    r.meta.emplace_back("shown", std::to_string(body.size()));
    r.meta.emplace_back("next_offset", std::to_string(sl.next));
    r.meta.emplace_back("mode", sl.whole_line ? "lines" : "bytes");
    r.meta.emplace_back("type", info.label);
    r.ok = true;
    return r;
}

}  // namespace

ToolDef def() {
    return {"file_read",
            "读取文件内容（可分段读）。参数:path(相对项目目录的路径)、"
            "offset(从第几字节开始读,默认 0)、limit(本次读多少字节;小于 40KB 的一律按 40KB 读)。"
            "按**整行**读取:窗口末行读完整,不切半行;整行超出上限 20% 才退回按字节截断。"
            "回执首行写清 offset/limit/总字节/本次字节数/文件类型/是否整行,以及下次的真实起点(next_offset)。"
            "支持直接读文本、Markdown(.md)、SVG(.svg 源码)；"
            "图片与其它二进制**读不了**（会告诉你它是什么、多大、该怎么处理）。",
            R"({"type":"object","properties":{"path":{"type":"string"},"offset":{"type":"integer"},"limit":{"type":"integer"}},"required":["path"]})",
            "path"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "file_read") {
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
    const json_mini::Value* v_path = args.get("path");
    const json_mini::Value* v_off = args.get("offset");
    const json_mini::Value* v_lim = args.get("limit");
    return readSegment(ctx, v_path ? v_path->asString() : std::string(),
                       v_off ? (long long)v_off->asNumber(0) : 0,
                       v_lim ? (long long)v_lim->asNumber(0) : 0);
}

}  // namespace agent::infra::builtin::file_read
