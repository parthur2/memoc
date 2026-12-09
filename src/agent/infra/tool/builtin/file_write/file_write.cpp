// builtin/file_write/file_write.cpp —— file_write 的定义与执行：写文件并回执字数（模型不用再起 shell 数）。
#include "infra/tool/builtin/file_write/file_write.h"

#include "../../../../../utils/support/json_mini.h"
#include "../../../../../utils/support/path_util.h"
#include "../../../../../utils/support/text_util.h"

#include <fstream>
#include <string>

namespace agent::infra::builtin::file_write {

namespace {

// 把内容写进目标文件：路径越界/建目录/打开失败都报错。
// 参数：ctx = 会话上下文；path_in = 模型给的路径；content = 要写的内容。
ToolResult writeFile(const AgentContext& ctx, const std::string& path_in,
                     const std::string& content) {
    ToolResult r;
    std::string abs;
    if (!memoc::util::resolveUnderRoot(path_in, ctx.project_dir, &abs, &r.error)) {
        r.ok = false;
        return r;
    }
    if (!memoc::util::ensureParentDir(abs)) {
        r.error = "mkdir parent failed: " + abs;
        r.ok = false;
        return r;
    }
    std::ofstream f(memoc::util::utf8Path(abs), std::ios::binary | std::ios::trunc);
    if (!f) {
        r.error = "open write failed: " + abs;
        r.ok = false;
        return r;
    }
    f.write(content.data(), (std::streamsize)content.size());
    if (!f) {
        r.error = "write failed: " + abs;
        r.ok = false;
        return r;
    }
    r.output = "wrote " + std::to_string(content.size()) + " bytes, " +
               std::to_string(memoc::util::utf8CharCount(content)) + " chars (" +
               std::to_string(memoc::util::utf8NonSpaceCharCount(content)) + " non-space)";
    r.meta.emplace_back("bytes", std::to_string(content.size()));
    r.meta.emplace_back("chars", std::to_string(memoc::util::utf8CharCount(content)));
    r.ok = true;
    return r;
}

}  // namespace

ToolDef def() {
    return {"file_write",
            "写文件：写入文件（覆盖整个文件，不追加）。"
            "参数:path(相对项目目录的路径)、content(文件内容)。",
            R"({"type":"object","properties":{"path":{"type":"string"},"content":{"type":"string"}},"required":["path","content"]})",
            "path"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "file_write") {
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
    const json_mini::Value* v_content = args.get("content");
    return writeFile(ctx, v_path ? v_path->asString() : std::string(),
                     v_content ? v_content->asString() : std::string());
}

}  // namespace agent::infra::builtin::file_write
