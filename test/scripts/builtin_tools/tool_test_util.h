// tool_test_util.h —— 内置工具全量闸门的共用断言、上下文与临时项目目录。
#pragma once

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_result.h"

namespace builtin_tools_test {

using agent::infra::AgentContext;
using agent::infra::ToolCall;
using agent::infra::ToolResult;

/// 累计失败数（任一 FAIL ⇒ 退出码 1）。
inline int& failCount() {
    static int n = 0;
    return n;
}

/// 打一条断言结果（PASS / FAIL + 细节）。
inline void check(bool ok, const std::string& name, const std::string& detail = "") {
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.empty() ? "" : " | ", detail.c_str());
    std::fflush(stdout);
    if (!ok) failCount()++;
}

/// 字符串包含判定。
inline bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

/// 取 meta 里的键值（没有则空串）。
inline std::string metaOf(const ToolResult& r, const std::string& key) {
    for (const auto& kv : r.meta) {
        if (kv.first == key) return kv.second;
    }
    return std::string();
}

/// 造一个临时项目目录（带 .git；ignore crate 需要 .git 存在 .gitignore 才生效）。
inline std::filesystem::path makeProject(const std::string& tag) {
    auto base = std::filesystem::temp_directory_path() / ("memoc_builtin_tools_" + tag);
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base / "sub", ec);
    std::filesystem::create_directories(base / ".git", ec);
    return base;
}

/// 造一个带项目目录的会话上下文。
inline AgentContext makeCtx(const std::string& project_dir) {
    AgentContext ctx;
    ctx.session_id = "builtin_tools_test";
    ctx.project_id = 1;
    ctx.conversation_id = 1;
    ctx.message_id = 1;
    ctx.project_dir = project_dir;
    ctx.llm.context_window = 131072;
    return ctx;
}

/// 写文件（二进制模式：Windows 文本模式会写 \r\n，断言里的 \n 对不上）。
inline void writeFileBytes(const std::filesystem::path& p, const std::string& data) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(data.data(), (std::streamsize)data.size());
}

/// 读文件的全部字节。
inline std::string readFileBytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

/// 造一次工具调用。
inline ToolCall makeCall(const std::string& name, const std::string& args_json) {
    ToolCall tc;
    tc.name = name;
    tc.arguments_json = args_json;
    return tc;
}

}  // namespace builtin_tools_test
