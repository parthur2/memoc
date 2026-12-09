// builtin/file_move/file_move.cpp —— file_move：把文件/目录移到另一个位置（可当重命名用）。
#include "infra/tool/builtin/file_move/file_move.h"

#include "../../../../../utils/support/file_trash.h"
#include "../../../../../utils/support/json_mini.h"
#include "../../../../../utils/support/path_util.h"

#include <filesystem>
#include <string>

namespace agent::infra::builtin::file_move {

namespace {

namespace fs = std::filesystem;

// 回执：写清源、目标、相对路径。
std::string renderMoved(const std::string& from_rel, const std::string& to_rel, bool overwritten) {
    std::string out = "[file_move] 已移动: " + from_rel + " -> " + to_rel + "\n";
    if (overwritten) out += "（目标已存在，已按 overwrite=true 覆盖）\n";
    return out;
}

/// 解析工具参数（path / to / overwrite）。
/// 参数：tc = 工具调用；path_in / to_in / overwrite = 出参；err = 错误原因。
bool parseMoveArgs(const ToolCall& tc, std::string* path_in, std::string* to_in, bool* overwrite,
                   std::string* err) {
    json_mini::Value args;
    try {
        args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json);
    } catch (const std::exception& ex) {
        *err = std::string("[bad_arguments] 工具参数不是合法 JSON：") + ex.what();
        return false;
    }
    const json_mini::Value* v_path = args.get("path");
    const json_mini::Value* v_to = args.get("to");
    const json_mini::Value* v_ow = args.get("overwrite");
    *path_in = v_path ? v_path->asString() : std::string();
    *to_in = v_to ? v_to->asString() : std::string();
    *overwrite = v_ow && (v_ow->type == json_mini::Value::Bool ? v_ow->b
                                                                : v_ow->asString() == "true");
    if (path_in->empty() || to_in->empty()) {
        *err = "[file_move_failed] 缺少 path（源）或 to（目标）。";
        return false;
    }
    return true;
}

/// 把相对路径解析成绝对路径，并做越界 / 存在性 / 同路径 / 回收站检查。
bool resolveMovePaths(const AgentContext& ctx, const std::string& path_in, const std::string& to_in,
                      std::string* src, std::string* dst, std::string* err) {
    if (ctx.project_dir.empty()) {
        *err = "[file_move_failed] 本会话没有项目目录。";
        return false;
    }
    if (!memoc::util::resolveUnderRoot(path_in, ctx.project_dir, src, err)) {
        *err = "[file_move_failed] " + *err;
        return false;
    }
    if (!memoc::util::resolveUnderRoot(to_in, ctx.project_dir, dst, err)) {
        *err = "[file_move_failed] " + *err;
        return false;
    }
    std::error_code ec;
    if (!fs::exists(memoc::util::utf8Path(*src), ec)) {
        *err = "[file_move_failed] 源不存在: " + path_in;
        return false;
    }
    if (*src == *dst) {
        *err = "[file_move_failed] 源和目标是同一个路径。";
        return false;
    }
    const std::string trash_root = memoc::util::trashRoot(ctx.project_dir);
    if (!trash_root.empty() && src->rfind(trash_root, 0) == 0) {
        *err = "[file_move_failed] 不能移动回收站里的东西。";
        return false;
    }
    return true;
}

/// 真搬：目标已存在时按 overwrite 决定报错还是覆盖。
bool performMove(const std::string& src, const std::string& dst, const std::string& to_in,
                 bool overwrite, bool* overwritten, std::string* err) {
    std::error_code ec;
    if (fs::exists(memoc::util::utf8Path(dst), ec)) {
        if (!overwrite) {
            *err = "[file_move_failed] 目标已存在: " + to_in +
                   "（要覆盖就加 overwrite=true；要删旧的用 file_delete）。";
            return false;
        }
        fs::remove_all(memoc::util::utf8Path(dst), ec);
        if (ec) {
            *err = "[file_move_failed] 覆盖目标失败: " + ec.message();
            return false;
        }
        *overwritten = true;
    }
    if (!memoc::util::ensureParentDir(dst)) {
        *err = "[file_move_failed] 建目标目录失败。";
        return false;
    }
    fs::rename(memoc::util::utf8Path(src), memoc::util::utf8Path(dst), ec);
    if (ec) {
        *err = "[file_move_failed] 移动失败: " + ec.message();
        return false;
    }
    return true;
}

}  // namespace

ToolDef def() {
    return {"file_move",
            "移动 / 重命名文件或目录。参数:path(源,相对项目目录)、"
            "to(目标的**最终相对路径**,相对项目目录)、"
            "overwrite(可选,目标已存在时是否覆盖,默认 false = 报错不覆盖)。"
            "目标目录不存在会自动建；移动目录会连整个目录树一起搬走。"
            "回执写清「从哪到哪」。",
            R"({"type":"object","properties":{"path":{"type":"string"},"to":{"type":"string"},)"
            R"("overwrite":{"type":"boolean","default":false}},"required":["path","to"]})",
            "path"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "file_move") {
        ToolResult r;
        r.ok = false;
        r.error = "unknown builtin: " + tc.name;
        return r;
    }
    std::string path_in;
    std::string to_in;
    std::string err;
    bool overwrite = false;
    if (!parseMoveArgs(tc, &path_in, &to_in, &overwrite, &err)) {
        ToolResult r;
        r.ok = false;
        r.error = err;
        return r;
    }
    std::string src;
    std::string dst;
    if (!resolveMovePaths(ctx, path_in, to_in, &src, &dst, &err)) {
        ToolResult r;
        r.ok = false;
        r.error = err;
        return r;
    }
    bool overwritten = false;
    if (!performMove(src, dst, to_in, overwrite, &overwritten, &err)) {
        ToolResult r;
        r.ok = false;
        r.error = err;
        return r;
    }
    const std::string from_rel = memoc::util::relativeUnderRoot(src, ctx.project_dir);
    const std::string to_rel = memoc::util::relativeUnderRoot(dst, ctx.project_dir);
    ToolResult r;
    r.ok = true;
    r.output = renderMoved(from_rel.empty() ? path_in : from_rel,
                           to_rel.empty() ? to_in : to_rel, overwritten);
    r.meta.emplace_back("from", from_rel.empty() ? path_in : from_rel);
    r.meta.emplace_back("to", to_rel.empty() ? to_in : to_rel);
    r.meta.emplace_back("overwritten", overwritten ? "1" : "0");
    return r;
}

}  // namespace agent::infra::builtin::file_move
