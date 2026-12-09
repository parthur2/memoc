// tool_file_dir.cpp —— file_dir 的行为闸门：输出与真实 dir 逐字对账 + 通配符 + 递归 + 越界。
// dir 是 Windows 命令 ⇒ 整组闸门只在 Windows 上跑（POSIX 上整组跳过）。
#include "tool_test_util.h"

#include "infra/tool/toolsmanager/tools_manager.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using builtin_tools_test::check;
using builtin_tools_test::contains;
using builtin_tools_test::makeCall;
using builtin_tools_test::makeCtx;
using builtin_tools_test::metaOf;
using builtin_tools_test::readFileBytes;
using builtin_tools_test::writeFileBytes;

namespace fs = std::filesystem;

#ifdef _WIN32

/// 按名调用内置工具（走真实分发路径）。
agent::infra::ToolResult callTool(const agent::infra::AgentContext& ctx, const std::string& name,
                                  const std::string& args) {
    return agent::infra::ToolsManager::instance().call(ctx, name, makeCall(name, args));
}

/// 跑一次真实的 dir 并把输出读回来（ASCII 路径 ⇒ 字节与工具的 UTF-8 输出一致）。
std::string readCmdDir(const std::string& path, bool recursive) {
    const fs::path out = fs::temp_directory_path() / "memoc_dircmp_out.txt";
    std::string cmdline = "cmd /c dir ";
    if (recursive) cmdline += "/s ";
    cmdline += "\"" + path + "\" > \"" + out.string() + "\" 2>&1";
    const int rc = std::system(cmdline.c_str());
    (void)rc;
    return readFileBytes(out);
}

/// 把文件的 mtime 设成指定时刻（验证 cmd 的日期/时间排版：2 位月日 + 2 位小时）。
void setFileTime(const fs::path& p, WORD year, WORD month, WORD day, WORD hour, WORD minute) {
    SYSTEMTIME st;
    std::memset(&st, 0, sizeof(st));
    st.wYear = year;
    st.wMonth = month;
    st.wDay = day;
    st.wHour = hour;
    st.wMinute = minute;
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return;
    HANDLE h = CreateFileW(p.wstring().c_str(), FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    SetFileTime(h, nullptr, nullptr, &ft);
    CloseHandle(h);
}

/// CRLF 归一成 LF（cmd 的重定向文件是 CRLF；工具输出用 LF）。
std::string normalizeEol(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') continue;
        out.push_back(s[i]);
    }
    return out;
}

/// 抹掉 "bytes free" 前面的数字（两次调用之间磁盘占用可能变）。
std::string maskFreeBytes(const std::string& s) {
    const std::string tail = " bytes free";
    std::string out = s;
    std::size_t pos = out.find(tail);
    while (pos != std::string::npos) {
        std::size_t beg = pos;
        while (beg > 0 && (std::isdigit((unsigned char)out[beg - 1]) || out[beg - 1] == ',')) --beg;
        out.replace(beg, pos - beg, "#");
        pos = out.find(tail, beg + tail.size());
    }
    return out;
}

/// 逐字比对工具输出与 dir 输出（抹掉易变数字后必须完全一致）。
void checkSameAsDir(const std::string& got, const std::string& want, const std::string& name) {
    const std::string a = maskFreeBytes(normalizeEol(got));
    const std::string b = maskFreeBytes(normalizeEol(want));
    if (a == b) {
        check(true, name);
        return;
    }
    std::size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) ++i;
    check(false, name, "首个不一致 @" + std::to_string(i) + " got=[" + a.substr(i, 60) +
                           "] want=[" + b.substr(i, 60) + "]");
}

/// 造一棵已知的目录树（a.txt 11 字节 / b.md 5 字节 / sub/c.txt 10 字节）。
void buildTree(const fs::path& base) {
    writeFileBytes(base / "a.txt", "hello world");
    writeFileBytes(base / "b.md", "12345");
    writeFileBytes(base / "sub" / "c.txt", "1234567890");
    setFileTime(base / "b.md", 2026, 1, 5, 3, 7);
}

/// file_dir：单层输出与真实 dir 逐字一致。
void testFileDirMatchesCmd(const agent::infra::AgentContext& ctx) {
    const fs::path base = fs::path(ctx.project_dir);
    buildTree(base);
    const std::string root = fs::canonical(base).string();
    const agent::infra::ToolResult r = callTool(ctx, "file_dir", "{\"path\":\"" + root + "\"}");
    check(r.ok, "file_dir 列目录成功", r.error);
    checkSameAsDir(r.output, readCmdDir(root, false), "file_dir 单层输出与 dir 逐字一致");
    check(metaOf(r, "files") == "2", "meta 给出文件数", metaOf(r, "files"));
    check(metaOf(r, "recursive") == "0", "meta 标出非递归", metaOf(r, "recursive"));
}

/// file_dir：递归输出与 dir /s 逐字一致（含 Total Files Listed 汇总块）。
void testFileDirRecursive(const agent::infra::AgentContext& ctx) {
    const std::string root = fs::canonical(fs::path(ctx.project_dir)).string();
    const agent::infra::ToolResult r =
        callTool(ctx, "file_dir", "{\"path\":\"" + root + "\",\"recursive\":true}");
    check(r.ok, "file_dir 递归列目录成功", r.error);
    checkSameAsDir(r.output, readCmdDir(root, true), "file_dir 递归输出与 dir /s 逐字一致");
    check(contains(r.output, "     Total Files Listed:"), "递归输出带总汇总块", r.output);
    check(metaOf(r, "recursive") == "1", "meta 标出递归", metaOf(r, "recursive"));
}

/// file_dir：通配符只列匹配项，且不列 . 与 ..（与 dir 的通配符口径一致）。
void testFileDirPattern(const agent::infra::AgentContext& ctx) {
    const std::string root = fs::canonical(fs::path(ctx.project_dir)).string();
    const agent::infra::ToolResult r =
        callTool(ctx, "file_dir", "{\"path\":\"" + root + "\",\"pattern\":\"*.txt\"}");
    check(r.ok, "file_dir 通配符列目录成功", r.error);
    checkSameAsDir(r.output, readCmdDir(root + "\\*.txt", false), "file_dir 通配符输出与 dir 逐字一致");
    check(!contains(r.output, "<DIR>"), "带通配符时不列目录项", r.output);
    check(!contains(r.output, "b.md"), "通配符过滤掉了不匹配的文件", r.output);
}

/// file_dir：越界路径 / 指向文件 / 参数非法都要报错。
void testFileDirEdges(const agent::infra::AgentContext& ctx) {
    const agent::infra::ToolResult bad = callTool(ctx, "file_dir", "{\"path\":\"../../etc\"}");
    check(!bad.ok, "file_dir 越界路径被拒", bad.error);
    const agent::infra::ToolResult notdir = callTool(ctx, "file_dir", "{\"path\":\"a.txt\"}");
    check(!notdir.ok && contains(notdir.error, "not a directory"), "file_dir 对文件报错", notdir.error);
    const agent::infra::ToolResult broken = callTool(ctx, "file_dir", "{not json");
    check(!broken.ok && contains(broken.error, "[bad_arguments]"), "file_dir 非法 JSON 被拒",
          broken.error);
    const agent::infra::ToolResult badnum =
        callTool(ctx, "file_dir", "{\"path\":\".\",\"max_entries\":\"abc\"}");
    check(!badnum.ok && contains(badnum.error, "[bad_param]"), "认不出的数值参数被拒", badnum.error);
}

#endif  // _WIN32

}  // namespace

namespace builtin_tools_test {

/// 跑「file_dir 行为」这一组。
void runFileDirSuite() {
#ifdef _WIN32
    const std::filesystem::path base = makeProject("file_dir");
    const agent::infra::AgentContext ctx = makeCtx(base.string());
    testFileDirMatchesCmd(ctx);
    testFileDirRecursive(ctx);
    testFileDirPattern(ctx);
    testFileDirEdges(ctx);
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
#else
    check(true, "file_dir 行为闸门跳过（非 Windows 没有 dir 可对账）");
#endif
}

}  // namespace builtin_tools_test
