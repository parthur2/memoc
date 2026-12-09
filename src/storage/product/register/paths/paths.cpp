// product/paths/paths.cpp —— 路径实现（stub：保留接口；完整迁移待第 7 批）
#include "paths/paths.h"

#include <cctype>
#include <cstdlib>
#include <ctime>
#include <fstream>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace agent::storage::product::paths {

std::filesystem::path fsPath(const std::string& s) {
#if defined(_WIN32)
    // UTF-8 → wide
    int wlen = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(wlen, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], wlen);
    return std::filesystem::path(w);
#else
    return std::filesystem::path(s);
#endif
}

std::string exeDir() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring w(buf);
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                    nullptr, 0, nullptr, nullptr);
    std::string out(len, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], len, nullptr, nullptr);
    auto pos = out.find_last_of("\\/");
    return pos == std::string::npos ? out : out.substr(0, pos);
#else
    return ".";
#endif
}

static std::string envOr(const char* key, const std::string& def) {
    const char* v = std::getenv(key);
    return (v && *v) ? std::string(v) : def;
}

std::string storageRoot() {
    std::string env = envOr("MEMOC_STORAGE_ROOT", "");
    if (!env.empty()) return env;
    return exeDir() + "/.memoc/workspace";
}

std::string logsRoot() {
    std::string env = envOr("MEMOC_LOGS_ROOT", "");
    if (!env.empty()) return env;
    return exeDir() + "/logs";
}

std::string registryDb(const std::string& root) { return root + "/registry.db"; }

std::string projectDir(const std::string& root, long long wsId, long long id) {
    return root + "/" + std::to_string(wsId) + "/" + std::to_string(id);
}

std::string projectDb(const std::string& root, long long wsId, long long id) {
    return projectDir(root, wsId, id) + "/project.db";
}

// 未指定项目库：<root>/<wsId>/0/project.db（pid 即目录名 ⇒ 与 project(0) 同一个库）。
// ⚠ 旧实现是 <root>/<wsId>/default/project.db，与 project(0) 算出的 0 目录**不是同一个库**
//   ⇒ 同一批会话在两处各写一份（数据分裂）。现统一到 pid 目录。
std::string inboxDb(const std::string& root, long long wsId) {
    return projectDb(root, wsId, 0);
}

std::string trashDir(const std::string& root) { return root + "/.trash"; }

void migrateRootRename() {
    // TODO: 旧 <exeDir>/workspace → <exeDir>/.memoc/workspace（默认 root 时做；env 覆盖时不做）
}

void migrateWsLayout(const std::string& root,
                     const std::function<long long(long long)>& resolveWs) {
    // TODO: 把 <root>/<id> 移到 <root>/<wsId>/<id>
    (void)root; (void)resolveWs;
}

std::string logDirForProject(std::string_view logs_root,
                             std::string_view project_path,
                             std::string_view conversation_id) {
    std::string proj_name = sanitizeDirName(project_path);
    return std::string(logs_root) + "/" + proj_name + "+" + std::string(conversation_id);
}

std::string normalizePath(std::string_view abs) {
    std::string s(abs);
    for (auto& c : s) if (c == '\\') c = '/';
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string normalizePathKey(std::string_view abs) {
    std::string s = normalizePath(abs);
    for (auto& c : s) c = (char)std::tolower(c);
    return s;
}

std::string sanitizeDirName(std::string_view name) {
    std::string s;
    for (char c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' ||
            c == '\\' || c == '|' || c == '?' || c == '*' || (c >= 0 && c < 32)) {
            continue;
        }
        s.push_back(c);
    }
    // 压缩空白
    std::string out;
    bool last_space = false;
    for (char c : s) {
        if (c == ' ' || c == '\t') {
            if (!last_space) out.push_back(' ');
            last_space = true;
        } else {
            out.push_back(c);
            last_space = false;
        }
    }
    if (out.size() > 32) out.resize(32);
    return out.empty() ? "project" : out;
}

bool ensureDir(const std::string& dir, std::string* err) {
    try {
        std::filesystem::create_directories(fsPath(dir));
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

bool pathExists(const std::string& p) {
    return std::filesystem::exists(fsPath(p));
}

bool isDirectory(const std::string& p) {
    return std::filesystem::is_directory(fsPath(p));
}

bool moveToTrash(const std::string& dir, const std::string& trash, std::string* err) {
    try {
        ensureDir(trash, nullptr);
        std::filesystem::path src = fsPath(dir);
        std::filesystem::path dst = fsPath(trash) / src.filename();
        if (std::filesystem::exists(dst)) {
            // 同名冲突：加时间戳后缀
            auto stamp = std::to_string((long long)std::time(nullptr));
            dst = fsPath(trash) / (src.filename().string() + "." + stamp);
        }
        std::filesystem::rename(src, dst);
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

}  // namespace agent::storage::product::paths