// builtin/file_delete/file_delete.cpp —— file_delete：软删除（移进回收站，保留 30 天）+ 还原。
#include "infra/tool/builtin/file_delete/file_delete.h"

#include "../../../../../utils/support/file_trash.h"
#include "../../../../../utils/support/json_mini.h"
#include "../../../../../utils/support/path_util.h"

#include <filesystem>
#include <string>

namespace agent::infra::builtin::file_delete {

namespace {

namespace fs = std::filesystem;

// 回执：把「删去哪了、怎么找回」讲清楚（模型要能据此继续干活）。
std::string renderDeleted(const std::string& origin, const std::string& stored,
                          const std::string& renamed) {
    std::string out = "[file_delete] 已移入回收站: " + origin + " -> " + stored +
                      "\n（回收站 = 项目目录下 " + std::string(memoc::util::kTrashDirRel) +
                      "，保留 " + std::to_string(memoc::util::kTrashKeepDays) +
                      " 天；到期自动清掉）\n";
    if (!renamed.empty()) {
        out += "同名的旧文件已让位改名: " + renamed + "\n";
    }
    out += "要找回它：调 file_delete 并传 restore=" + stored + "\n";
    return out;
}

// 回执：还原结果。
std::string renderRestored(const std::string& origin, const std::string& stored) {
    return "[file_delete] 已从回收站还原: " + stored + " -> " + origin + "\n";
}

// 还原：把回收站条目搬回原处。
ToolResult doRestore(const AgentContext& ctx, const std::string& stored_rel) {
    ToolResult r;
    std::string origin;
    std::string err;
    if (!memoc::util::trashRestore(ctx.project_dir, stored_rel, &origin, &err)) {
        r.ok = false;
        r.error = "[file_delete_failed] " + err;
        return r;
    }
    r.ok = true;
    r.output = renderRestored(origin, stored_rel);
    r.meta.emplace_back("restored", origin);
    r.meta.emplace_back("op", "restore");
    return r;
}

// 软删除：把 path 移进回收站。
ToolResult doDelete(const AgentContext& ctx, const std::string& path_in) {
    ToolResult r;
    if (ctx.project_dir.empty()) {
        r.ok = false;
        r.error = "[file_delete_failed] 本会话没有项目目录，不能删。";
        return r;
    }
    std::string abs;
    std::string err;
    if (!memoc::util::resolveUnderRoot(path_in, ctx.project_dir, &abs, &err)) {
        r.ok = false;
        r.error = "[file_delete_failed] " + err;
        return r;
    }
    std::error_code ec;
    const std::string trash_root = memoc::util::trashRoot(ctx.project_dir);
    const std::string rel = memoc::util::relativeUnderRoot(abs, ctx.project_dir);
    if (rel.empty()) {
        r.ok = false;
        r.error = "[file_delete_failed] 不能删项目根目录。";
        return r;
    }
    if (!trash_root.empty() && abs.rfind(trash_root, 0) == 0) {
        r.ok = false;
        r.error = "[file_delete_failed] 不能删回收站里的东西（" +
                  std::string(memoc::util::kTrashDirRel) + " 目录由工具维护）。";
        return r;
    }
    if (!fs::exists(memoc::util::utf8Path(abs), ec)) {
        r.ok = false;
        r.error = "[file_delete_failed] 文件不存在: " + path_in;
        return r;
    }
    const memoc::util::TrashMoveResult mv =
        memoc::util::trashMove(ctx.project_dir, abs, rel);
    if (!mv.ok) {
        r.ok = false;
        r.error = "[file_delete_failed] " + mv.err;
        return r;
    }
    memoc::util::trashPurgeExpired(ctx.project_dir);
    r.ok = true;
    r.output = renderDeleted(rel, mv.stored, mv.renamed);
    r.meta.emplace_back("origin", rel);
    r.meta.emplace_back("stored", mv.stored);
    r.meta.emplace_back("op", "delete");
    if (!mv.renamed.empty()) r.meta.emplace_back("renamed", mv.renamed);
    return r;
}

}  // namespace

ToolDef def() {
    return {"file_delete",
            "删除文件或目录（**软删除**：移进项目内回收站，不会真删，保留 30 天，到期自动清掉）。"
            "参数:path(要删的文件/目录,相对项目目录)、"
            "restore(可选,回收站里的路径,相对项目目录;给了就执行「还原」而不是删除)。"
            "回收站 = 项目目录下 memoc/tmp/remove/，**保留原来的相对路径结构**；"
            "同名时旧文件自动加序号让位(a.txt → a.1.txt)，并记进索引。"
            "回执写清删去哪了、怎么还原。",
            R"({"type":"object","properties":{"path":{"type":"string"},)"
            R"("restore":{"type":"string"}}})",
            "path"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "file_delete") {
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
    const json_mini::Value* v_restore = args.get("restore");
    const std::string path_in = v_path ? v_path->asString() : std::string();
    const std::string restore_in = v_restore ? v_restore->asString() : std::string();
    if (!restore_in.empty()) return doRestore(ctx, restore_in);
    if (path_in.empty()) {
        ToolResult r;
        r.ok = false;
        r.error = "[file_delete_failed] 缺少 path（要删的路径）或 restore（要还原的回收站路径）。";
        return r;
    }
    return doDelete(ctx, path_in);
}

}  // namespace agent::infra::builtin::file_delete
