// midware/agent_config_support.cpp —— agent_config.cpp 的 TU 私有路径 / config 源 helpers

#include "agent_config_internal.h"
#include "../_util/midware.h"   // DirU8 / WriteErrorLog / Log
#include "support/path_util.h"
#include "../utils/support/settings.h"    // agent::kRuntimeConfigDirName（<exeDir>\.memoc\ 目录名）

#include <cctype>
#include <cstdlib>   // POSIX getenv
#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
  // Windows 平台：_dupenv_s 避免 std::getenv 触发的 C4996 弃用警告。
#else
  // POSIX：直接 std::getenv 即可。
#endif

namespace midware {

// ==================== 基础路径 helpers ====================

std::string cachedExeDir() {
    static std::string s = DirU8();
    return s;
}

std::string normalizePath(std::string p) {
    for (auto& c : p) if (c == '\\') c = '/';
    while (!p.empty() && (p.back() == '/' || p.back() == ' ')) p.pop_back();
    return p;
}

std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::string sep;
    char lastCh = a.back();
    if (lastCh != '/' && lastCh != '\\') sep = "/";
    return normalizePath(a + sep + b);
}

// ==================== sid8 ====================

std::string sid8(const std::string& sid) {
    if (sid.empty()) return "default";
    size_t n = sid.size() < 8 ? sid.size() : 8;
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; i++) {
        char c = sid[i];
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        out += c;
    }
    return out;
}

// ==================== webview / mcp / llmlog 段（读 registry.db 配置表）====================

WebviewBlock readWebviewBlockFromStore(const midware::ConfigStore& cs) {
    WebviewBlock wb;
    constexpr midware::CfgDiag* kNoDiag = nullptr;

    wb.project_dir       = cs.getStr("webview", "project_dir", "", kNoDiag, nullptr);
    wb.project_scope     = cs.getEnum("webview", "project_scope", "shared",
                                      {"shared", "per_session"}, kNoDiag, nullptr);
    wb.chat_stream       = cs.getBool("webview", "chat_stream", true, kNoDiag, nullptr);
    wb.history_max_turns = cs.getInt("webview", "history_max_turns", 50, kNoDiag, nullptr);
    wb.cdp_port          = cs.getInt("webview", "cdp_port", 9222, kNoDiag, nullptr);
    wb.ws_events         = cs.getBool("webview", "ws_events", true, kNoDiag, nullptr);
    wb.ws_events_bind    = cs.getStr("webview", "ws_events_bind", "127.0.0.1", kNoDiag, nullptr);
    wb.ws_buffer_frames  = cs.getInt("webview", "ws_buffer_frames", 2000, kNoDiag, nullptr);
    wb.ws_buffer_bytes   = cs.getInt("webview", "ws_buffer_bytes", 2097152, kNoDiag, nullptr);
    wb.ws_ping_interval_sec = cs.getInt("webview", "ws_ping_interval_sec", 15, kNoDiag, nullptr);
    wb.ws_idle_timeout_sec = cs.getInt("webview", "ws_idle_timeout_sec", 90, kNoDiag, nullptr);

    wb.mcp_server_cmd   = cs.getStr("agent.mcp", "server_cmd", "", kNoDiag, nullptr);
    wb.mcp_server_scope = cs.getEnum("agent.mcp", "scope", "per_session",
                                     {"per_session", "shared"}, kNoDiag, nullptr);
    wb.llmlog_dir       = cs.getStr("agent.llmlog", "dir", "", kNoDiag, nullptr);
    return wb;
}

// ==================== project_dir 解析（拆 4 步）====================

namespace {

bool isAbsolutePath(const std::string& norm) {
    if (norm.empty()) return false;
    if (norm[0] == '/') return true;
    return norm.size() >= 3 && norm[1] == ':' && (norm[2] == '/' || norm[2] == '\\');
}

// 一次性尝试 canonicalize + create_directories；失败返回空串。
std::string tryOncePath(const std::string& p) {
    std::error_code ec;
    auto fsPath = memoc::util::utf8Path(p);
    auto w = std::filesystem::weakly_canonical(fsPath, ec);
    if (ec) return {};
    std::filesystem::create_directories(w, ec);
    if (ec) return {};
    auto u8 = w.u8string();
    std::string out(reinterpret_cast<const char*>(u8.data()), u8.size());
    return normalizePath(out);
}

// 计算 project_dir 的主候选路径（按 cfgVal + exeDir 锚定）。
// 返回 (candidatePath, fallbackTag)：
//   fallbackTag ∈ { "fallback=default", "fallback=relative", "fallback=absolute" }
std::pair<std::string, std::string> computeProjectCandidate(
    const std::string& cfgVal, const std::string& exeDir) {
    if (cfgVal.empty()) {
        return { joinPath(exeDir, "workspace/default"), "fallback=default" };
    }
    std::string norm = normalizePath(cfgVal);
    if (!isAbsolutePath(norm)) {
        return { joinPath(exeDir, norm), "fallback=relative" };
    }
    return { norm, "fallback=absolute" };
}

// 失败回落路径：Windows %LOCALAPPDATA% / POSIX $XDG_DATA_HOME or $HOME。
std::string projectDirFallback(const std::string& exeDir) {
#ifdef _WIN32
    char* localAppBuf = nullptr; size_t localAppLen = 0;
    std::string localApp;
    if (_dupenv_s(&localAppBuf, &localAppLen, "LOCALAPPDATA") == 0 && localAppBuf) {
        localApp = localAppBuf;
        free(localAppBuf);
    }
    std::string fb = localApp.empty() ? exeDir : localApp;
    return joinPath(fb, "memoc/workspace/default");
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    std::string fb = xdg ? xdg : (home ? home : exeDir);
    return joinPath(fb, "memoc/workspace/default");
#endif
}

} // anonymous (project_dir 解析 helpers)

std::string resolveAndEnsureProjectDir(const std::string& cfgVal,
                                       const std::string& exeDir) {
    auto [base, fallback] = computeProjectCandidate(cfgVal, exeDir);
    if (auto ok = tryOncePath(base); !ok.empty()) return ok;

    std::string fbPath = projectDirFallback(exeDir);
    if (auto ok2 = tryOncePath(fbPath); !ok2.empty()) {
        WriteErrorLog("project_dir 解析失败 %s，回落到 %s（%s）",
                      cfgVal.c_str(), fbPath.c_str(), fallback.c_str());
        return ok2;
    }
    WriteErrorLog("project_dir 兜底失败 %s -> %s", cfgVal.c_str(), fbPath.c_str());
    return cfgVal.empty() ? joinPath(exeDir, "workspace/default") : cfgVal;
}

// ==================== llmlog_dir 解析（拆 3 步）====================

namespace {

// llmlog_dir 的 fallback 路径（Windows LOCALAPPDATA / POSIX XDG_DATA_HOME）。
std::string logDirFallbackPath(const std::string& exeDir) {
#ifdef _WIN32
    char* localAppBuf = nullptr; size_t localAppLen = 0;
    std::string localApp;
    if (_dupenv_s(&localAppBuf, &localAppLen, "LOCALAPPDATA") == 0 && localAppBuf) {
        localApp = localAppBuf;
        free(localAppBuf);
    }
    std::string fb = localApp.empty() ? exeDir : localApp;
    return joinPath(fb, "memoc/logs");
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    std::string fb = xdg ? xdg : (home ? home : exeDir);
    return joinPath(fb, ".local/share/memoc/logs");
#endif
}

// 计算 llmlog_dir 的主候选路径（按 cfgDir + exeDir 锚定）。
std::string buildLogCandidate(const std::string& cfgDir, const std::string& exeDir) {
    if (cfgDir.empty()) return joinPath(exeDir, "logs");
    std::string norm = normalizePath(cfgDir);
    return isAbsolutePath(norm) ? norm : joinPath(exeDir, norm);
}

} // anonymous (llmlog_dir 解析 helpers)

std::string resolveLogDir(const std::string& cfgDir, const std::string& exeDir) {
    auto tryEnsure = [](const std::string& p) -> bool {
        std::error_code ec;
        std::filesystem::create_directories(memoc::util::utf8Path(p), ec);
        return !ec;
    };

    std::string candidate = buildLogCandidate(cfgDir, exeDir);
    if (tryEnsure(candidate)) return candidate;

    std::string fb = logDirFallbackPath(exeDir);
    if (tryEnsure(fb)) {
        WriteErrorLog("llmlog_dir 解析失败 %s，回落到 %s", candidate.c_str(), fb.c_str());
        return fb;
    }
    WriteErrorLog("llmlog_dir 兜底失败 %s -> %s", candidate.c_str(), fb.c_str());
    return candidate;
}

} // namespace midware
