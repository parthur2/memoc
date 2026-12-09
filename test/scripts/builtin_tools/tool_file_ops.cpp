// tool_file_ops.cpp —— file_delete（软删除）/ file_move / file_read 新类型的行为闸门。
#include "tool_test_util.h"

#include "infra/tool/toolsmanager/tools_manager.h"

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

namespace fs = std::filesystem;

/// 按名调用内置工具（走真实分发路径）。
agent::infra::ToolResult callTool(const agent::infra::AgentContext& ctx, const std::string& name,
                                  const std::string& args) {
    return agent::infra::ToolsManager::instance().call(ctx, name, makeCall(name, args));
}

/// 项目内路径是否存在。
bool pathExists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

// ---- file_delete：软删除 ----

/// 软删除：文件被移进回收站、原位消失、回收站里保留相对路径、索引有记录。
void testFileDeleteSoft(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    writeFileBytes(base / "sub" / "a.txt", "hello delete");
    const agent::infra::ToolResult r =
        callTool(ctx, "file_delete", "{\"path\":\"sub/a.txt\"}");
    check(r.ok, "file_delete 软删除成功", r.error);
    check(!pathExists(base / "sub" / "a.txt"), "原路径上的文件已消失");
    const fs::path trashed = base / "memoc" / "tmp" / "remove" / "sub" / "a.txt";
    check(pathExists(trashed), "文件进了回收站且保留原相对路径结构", trashed.string());
    check(readFileBytes(trashed) == "hello delete", "回收站里的文件内容没变");
    check(contains(r.output, "memoc/tmp/remove"), "回执写清进了回收站", r.output);
    check(contains(r.output, "restore="), "回执给出还原方法", r.output);
    check(metaOf(r, "origin") == "sub/a.txt", "meta 给出原相对路径", metaOf(r, "origin"));
    check(metaOf(r, "op") == "delete", "meta 标出是删除操作", metaOf(r, "op"));

    const fs::path index = base / "memoc" / "tmp" / "remove" / "index.jsonl";
    check(pathExists(index), "回收站里有索引文件");
    const std::string idx = readFileBytes(index);
    check(contains(idx, "sub/a.txt"), "索引记下了原路径", idx.substr(0, 200));
    check(contains(idx, "\"ts\":"), "索引记下了删除时刻", idx.substr(0, 200));
}

/// 同名重名：旧文件加序号让位，新文件占原名。
void testFileDeleteSameName(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    writeFileBytes(base / "dup.txt", "v1");
    check(callTool(ctx, "file_delete", "{\"path\":\"dup.txt\"}").ok, "第一次删除成功");
    writeFileBytes(base / "dup.txt", "v2");
    const agent::infra::ToolResult r = callTool(ctx, "file_delete", "{\"path\":\"dup.txt\"}");
    check(r.ok, "第二次删除成功", r.error);
    const fs::path kept = base / "memoc" / "tmp" / "remove" / "dup.txt";
    const fs::path renamed = base / "memoc" / "tmp" / "remove" / "dup.1.txt";
    check(pathExists(kept) && readFileBytes(kept) == "v2", "新文件占了原名");
    check(pathExists(renamed) && readFileBytes(renamed) == "v1", "旧文件加序号让位（dup.1.txt）");
    check(contains(r.output, "dup.1.txt"), "回执写清让位改名", r.output);
    check(metaOf(r, "renamed").empty() == false, "meta 记下让位的旧路径", metaOf(r, "renamed"));
}

/// 还原：按回执里的路径把文件放回原处。
void testFileDeleteRestore(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    writeFileBytes(base / "back.txt", "restore me");
    check(callTool(ctx, "file_delete", "{\"path\":\"back.txt\"}").ok, "删除成功");
    const std::string stored = "memoc/tmp/remove/back.txt";
    const agent::infra::ToolResult r =
        callTool(ctx, "file_delete", "{\"restore\":\"" + stored + "\"}");
    check(r.ok, "还原成功", r.error);
    check(pathExists(base / "back.txt"), "文件回到原位");
    check(readFileBytes(base / "back.txt") == "restore me", "还原后内容没变");
    check(metaOf(r, "op") == "restore", "meta 标出是还原操作", metaOf(r, "op"));
    const agent::infra::ToolResult again =
        callTool(ctx, "file_delete", "{\"restore\":\"" + stored + "\"}");
    check(!again.ok, "同一条不能再还原第二次", again.error);
}

/// 边界：越界 / 不存在 / 不能删回收站自己。
void testFileDeleteGuards(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    {
        const agent::infra::ToolResult r = callTool(ctx, "file_delete", "{\"path\":\"../escape.txt\"}");
        check(!r.ok && contains(r.error, "escapes project_dir"), "越界路径被拒", r.error);
    }
    {
        const agent::infra::ToolResult r = callTool(ctx, "file_delete", "{\"path\":\"nope.txt\"}");
        check(!r.ok && contains(r.error, "文件不存在"), "不存在的文件报错", r.error);
    }
    {
        writeFileBytes(base / "keep" / "x.txt", "x");
        const agent::infra::ToolResult r =
            callTool(ctx, "file_delete", "{\"path\":\"memoc/tmp/remove/x.txt\"}");
        check(!r.ok && contains(r.error, "回收站"), "不许删回收站里的东西", r.error);
    }
    {
        const agent::infra::ToolResult r = callTool(ctx, "file_delete", "{}");
        check(!r.ok, "既没 path 也没 restore 时报错", r.error);
    }
}

// ---- file_move：移动 / 改名 ----

/// 移动：源消失、目标在、回执给出相对路径。
void testFileMove(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    writeFileBytes(base / "src.txt", "move me");
    const agent::infra::ToolResult r =
        callTool(ctx, "file_move", "{\"path\":\"src.txt\",\"to\":\"out/dst.txt\"}");
    check(r.ok, "file_move 移动成功", r.error);
    check(!pathExists(base / "src.txt"), "源路径已消失");
    check(pathExists(base / "out" / "dst.txt"), "目标路径存在（父目录自动建）");
    check(readFileBytes(base / "out" / "dst.txt") == "move me", "内容没变");
    check(metaOf(r, "from") == "src.txt", "meta 给出源相对路径", metaOf(r, "from"));
    check(metaOf(r, "to") == "out/dst.txt", "meta 给出目标相对路径", metaOf(r, "to"));
}

/// 目标已存在：默认报错；overwrite=true 才覆盖。
void testFileMoveOverwrite(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    writeFileBytes(base / "m1.txt", "one");
    writeFileBytes(base / "m2.txt", "two");
    const agent::infra::ToolResult r = callTool(ctx, "file_move", "{\"path\":\"m1.txt\",\"to\":\"m2.txt\"}");
    check(!r.ok && contains(r.error, "目标已存在"), "目标已存在时报错（不覆盖）", r.error);
    check(pathExists(base / "m1.txt"), "源还在（没动）");
    const agent::infra::ToolResult r2 =
        callTool(ctx, "file_move", "{\"path\":\"m1.txt\",\"to\":\"m2.txt\",\"overwrite\":true}");
    check(r2.ok, "overwrite=true 时覆盖成功", r2.error);
    check(readFileBytes(base / "m2.txt") == "one", "目标内容被覆盖成源内容");
    check(!pathExists(base / "m1.txt"), "覆盖后源消失");
}

/// 目录整体搬走 + 边界。
void testFileMoveDir(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    std::error_code ec;
    fs::create_directories(base / "d1", ec);
    writeFileBytes(base / "d1" / "f.txt", "dir file");
    const agent::infra::ToolResult r =
        callTool(ctx, "file_move", "{\"path\":\"d1\",\"to\":\"d2\"}");
    check(r.ok, "目录整体移动成功", r.error);
    check(!pathExists(base / "d1"), "原目录没了");
    check(pathExists(base / "d2" / "f.txt"), "目录树整个搬走了");
    {
        const agent::infra::ToolResult bad = callTool(ctx, "file_move", "{\"path\":\"../x\",\"to\":\"y\"}");
        check(!bad.ok && contains(bad.error, "escapes project_dir"), "越界源被拒", bad.error);
    }
    {
        const agent::infra::ToolResult bad = callTool(ctx, "file_move", "{\"path\":\"d2\",\"to\":\"../y\"}");
        check(!bad.ok && contains(bad.error, "escapes project_dir"), "越界目标被拒", bad.error);
    }
    {
        const agent::infra::ToolResult bad = callTool(ctx, "file_move", "{\"path\":\"ghost.txt\",\"to\":\"g2.txt\"}");
        check(!bad.ok && contains(bad.error, "源不存在"), "源不存在时报错", bad.error);
    }
}

// ---- file_read：新增的类型识别 ----

/// md / svg 直接读；二进制与图片明确报错。
void testFileReadKinds(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    writeFileBytes(base / "doc.md", "# 标题\n\n正文。\n");
    writeFileBytes(base / "pic.svg",
                   "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\">"
                   "<text x=\"1\" y=\"9\">hi</text></svg>");
    writeFileBytes(base / "blob.bin", std::string("ab\0cd\x01\x02", 6));
    writeFileBytes(base / "raw.png", std::string("\x89PNG\r\n\x1a\n", 8) +
                                         std::string("\0\0\0\rIHDR", 8) + std::string("\0\0\x00\x40", 4) +
                                         std::string("\0\0\x00\x20", 4) + "rest");
    {
        const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"doc.md\"}");
        check(r.ok, "md 文档能直接读", r.error);
        check(contains(r.output, "标题"), "md 正文读出来了", r.output);
        check(metaOf(r, "type") == "markdown", "meta 标出 markdown", metaOf(r, "type"));
        check(contains(r.output, "type=markdown"), "回执头写清类型", r.output);
    }
    {
        const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"pic.svg\"}");
        check(r.ok, "svg 能直接读", r.error);
        check(contains(r.output, "<svg"), "svg 源码读出来了", r.output);
        check(metaOf(r, "type") == "svg", "meta 标出 svg", metaOf(r, "type"));
    }
    {
        const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"blob.bin\"}");
        check(!r.ok, "二进制文件读不了", r.output);
        check(contains(r.error, "二进制"), "错误说明是二进制", r.error);
        check(contains(r.error, "字节"), "错误给出大小", r.error);
        check(contains(r.error, "shell"), "错误给出替代办法", r.error);
        check(metaOf(r, "type") == "binary", "meta 标出 binary", metaOf(r, "type"));
    }
    {
        const agent::infra::ToolResult r = callTool(ctx, "file_read", "{\"path\":\"raw.png\"}");
        check(!r.ok, "图片读不了（像素不是文本）", r.output);
        check(contains(r.error, "图片"), "错误说明是图片", r.error);
        check(metaOf(r, "type") == "image", "meta 标出 image", metaOf(r, "type"));
    }
}

}  // namespace

namespace builtin_tools_test {

void runFileOpsSuite() {
    const fs::path base = makeProject("file_ops");
    const AgentContext ctx = makeCtx(base.string());
    testFileDeleteSoft(ctx);
    testFileDeleteSameName(ctx);
    testFileDeleteRestore(ctx);
    testFileDeleteGuards(ctx);
    testFileMove(ctx);
    testFileMoveOverwrite(ctx);
    testFileMoveDir(ctx);
    testFileReadKinds(ctx);
}

}  // namespace builtin_tools_test
