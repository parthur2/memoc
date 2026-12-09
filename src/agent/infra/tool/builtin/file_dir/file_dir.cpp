// builtin/file_dir/file_dir.cpp —— file_dir 的定义与执行：输出与 Windows dir 逐字同格式。
#include "infra/tool/builtin/file_dir/file_dir.h"

#include "infra/tool/builtin/file_dir/dir_format.h"
#include "infra/tool/builtin/file_dir/dir_scan.h"
#include "support/ctx_limit.h"
#include "support/json_mini.h"
#include "support/path_util.h"
#include "support/text_util.h"

#include <string>

namespace agent::infra::builtin::file_dir {

namespace {

// 取字符串字段（缺字段 ⇒ 空串）。
std::string strField(const json_mini::Value& obj, const char* key) {
    const json_mini::Value* v = obj.get(key);
    return v ? v->asString() : std::string();
}

// 取布尔字段（入口已按 schema 归一；这里额外容忍字符串写法）。
bool boolField(const json_mini::Value& obj, const char* key) {
    const json_mini::Value* v = obj.get(key);
    if (!v) return false;
    if (v->type == json_mini::Value::Bool) return v->b;
    if (v->type == json_mini::Value::String) {
        return v->str == "true" || v->str == "1" || v->str == "yes" || v->str == "on";
    }
    return false;
}

// 取整数字段（入口已按 schema 归一；这里额外容忍字符串写法）。
long long intField(const json_mini::Value& obj, const char* key, long long dflt) {
    const json_mini::Value* v = obj.get(key);
    if (!v) return dflt;
    double d = 0;
    if (!json_mini::toNumber(*v, &d)) return dflt;
    return (long long)d;
}

// 要列的目录：path 缺省 = 项目根目录；给了就必须在项目目录之内。
bool resolveTarget(const AgentContext& ctx, const std::string& path_in, std::string* abs,
                   std::string* err) {
    if (path_in.empty() && ctx.project_dir.empty()) {
        if (err) *err = "file_dir 需要 path（本会话没有项目目录）";
        return false;
    }
    return memoc::util::resolveUnderRoot(path_in.empty() ? std::string(".") : path_in,
                                          ctx.project_dir, abs, err);
}

// 一个目录块（头 + 条目 + 汇总行）；with_dir_summary = 带上 Dir(s) 汇总行。
std::string renderBlock(const DirBlock& b, const VolumeInfo& vol, bool with_dir_summary) {
    std::string out = formatDirectoryHeader(b.abs_path) + "\n\n";
    long long files = 0;
    long long dirs = 0;
    unsigned long long bytes = 0;
    for (const DirEntry& e : b.entries) {
        out += formatEntryLine(e) + "\n";
        if (e.is_dir) {
            ++dirs;
        } else {
            ++files;
            bytes += e.size;
        }
    }
    out += formatFileSummary(files, bytes) + "\n";
    if (with_dir_summary) out += formatDirSummary(dirs, vol.free_bytes) + "\n";
    return out;
}

// 整份输出：卷头 + 各目录块 +（递归时）Total Files Listed 汇总块。
std::string renderOutput(const ScanResult& scan, const VolumeInfo& vol, bool recursive) {
    std::string out;
    const std::string head = formatVolumeHeader(vol);
    if (!head.empty()) out += head + "\n\n";
    for (std::size_t i = 0; i < scan.blocks.size(); ++i) {
        if (i > 0) out += "\n";
        out += renderBlock(scan.blocks[i], vol, !recursive);
    }
    if (recursive) {
        out += "\n";
        out += formatTotalHeader() + "\n";
        out += formatFileSummary(scan.total_files, scan.total_bytes) + "\n";
        out += formatDirSummary(scan.total_dirs, vol.free_bytes) + "\n";
    }
    return out;
}

// 收口：渲染输出（必要时截断）+ 填 meta。
ToolResult makeResult(const ScanResult& scan, const VolumeInfo& vol, const std::string& abs,
                      bool recursive, long long max_entries, long long cap) {
    std::string out = renderOutput(scan, vol, recursive);
    if (scan.truncated) {
        out += "[file_dir] 已截断：条目达到上限 max_entries=" + std::to_string(max_entries) +
               "，还有条目未列出。\n";
    }
    if ((long long)out.size() > cap) {
        out = memoc::util::utf8Truncate(out, (std::size_t)cap) +
              "\n[file_dir] 输出已截断（超过工具输出上限）\n";
    }
    ToolResult r;
    r.output = out;
    r.meta.emplace_back("path", abs);
    r.meta.emplace_back("files", std::to_string(scan.total_files));
    r.meta.emplace_back("dirs", std::to_string(scan.total_dirs));
    r.meta.emplace_back("bytes", std::to_string(scan.total_bytes));
    r.meta.emplace_back("recursive", recursive ? "1" : "0");
    r.meta.emplace_back("truncated", scan.truncated ? "1" : "0");
    r.ok = true;
    return r;
}

}  // namespace

ToolDef def() {
    return {"file_dir",
            "列目录：列出目录内容（等价 Windows dir；可按通配符找文件、可递归子目录）。"
            "参数:path(可选,目录路径,相对项目目录;缺省=项目根目录)、"
            "pattern(可选,文件名通配符,* 与 ?;给了就只列匹配项,不含 . 与 ..)、"
            "recursive(可选,true=递归子目录,等价 dir /s)、"
            "max_depth(可选,递归深度上限,0=只看本层)、"
            "max_entries(可选,最多列多少条目,防刷屏)。"
            "输出与 dir 同格式:卷头两行 + 每个目录一个 \" Directory of <路径>\" 块 + "
            "条目行(时间戳/大小/<DIR>) + \"N File(s)\" 与 \"N Dir(s) ... bytes free\" 汇总行。",
            R"({"type":"object","properties":{"path":{"type":"string"},"pattern":{"type":"string"},)"
            R"("recursive":{"type":"boolean"},"max_depth":{"type":"integer"},)"
            R"("max_entries":{"type":"integer"}}})",
            "path"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "file_dir") {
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
    std::string abs;
    std::string err;
    if (!resolveTarget(ctx, strField(args, "path"), &abs, &err)) {
        ToolResult r;
        r.ok = false;
        r.error = err;
        return r;
    }
    ScanOptions opt;
    opt.pattern = strField(args, "pattern");
    opt.recursive = boolField(args, "recursive");
    opt.max_depth = (int)intField(args, "max_depth", -1);
    opt.max_entries = intField(args, "max_entries", 0);
    const ScanResult scan = scanDirectory(abs, opt);
    if (!scan.error.empty()) {
        ToolResult r;
        r.ok = false;
        r.error = scan.error;
        return r;
    }
    const VolumeInfo vol = queryVolumeInfo(abs);
    const long long cap = memoc::util::toolOutputLimitBytes(ctx.llm.context_window);
    return makeResult(scan, vol, abs, opt.recursive, opt.max_entries, cap);
}

}  // namespace agent::infra::builtin::file_dir
