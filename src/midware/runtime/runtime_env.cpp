// runtime_env.cpp —— 运行时环境：PATH 组装与 skillhub 变量
#include "runtime_env.h"

#include "runtime_catalog.h"
#include "support/path_util.h"
#include "support/text_util.h"

#include <cstdlib>
#include <filesystem>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace midware::runtime {

namespace {

namespace fs = std::filesystem;

/// PATH 分隔符（Windows 用 ; ，POSIX 用 :）。
#ifdef _WIN32
const char kPathSep = ';';
#else
const char kPathSep = ':';
#endif

/// 目录存在才加进 PATH（不存在的目录塞进 PATH 只会让人以为装好了）。
bool appendIfExists(std::vector<std::string>* dirs, const std::string& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    if (!fs::exists(memoc::util::utf8Path(dir), ec)) return false;
    dirs->push_back(dir);
    return true;
}

}  // namespace
std::string envValueOf(const char* key) {
#ifdef _WIN32
    // 🔴 两段式取长度：缓冲区不够时 API 只返回所需长度（不报错），
    //    固定小缓冲会把长值（如 1700+ 字符的 PATH）静默读成空串。
    const std::wstring wkey = memoc::util::utf8ToWide(key);
    const DWORD need = GetEnvironmentVariableW(wkey.c_str(), nullptr, 0);
    if (need == 0) return std::string();
    std::wstring buf(static_cast<size_t>(need), L'\0');
    const DWORD n = GetEnvironmentVariableW(wkey.c_str(), &buf[0], need);
    if (n == 0 || n >= need) return std::string();
    buf.resize(static_cast<size_t>(n));
    return memoc::util::wideToUtf8(buf);
#else
    const char* v = std::getenv(key);
    return (v && *v) ? std::string(v) : std::string();
#endif
}

std::string userHomeDir() {
    std::string home = envValueOf("HOME");
    if (!home.empty()) return home;
    home = envValueOf("USERPROFILE");
    if (!home.empty()) return home;
    const std::string drive = envValueOf("HOMEDRIVE");
    const std::string path = envValueOf("HOMEPATH");
    if (!drive.empty() && !path.empty()) return drive + path;
    return std::string();
}

std::string skillsDirOf(const std::string& storageRoot) {
    return storageRoot + "/skills";
}

std::string runtimePathPrefix(const std::string& storageRoot, const std::string& exeDir,
                              const std::map<std::string, std::vector<std::string>>& envDirs) {
    std::vector<std::string> dirs;
    dirs.push_back(storageRoot + "/shims");
    for (const auto& kv : envDirs) {
        for (const auto& dir : kv.second) {
            appendIfExists(&dirs, dir);
        }
    }
    const std::string home = userHomeDir();
    if (!home.empty()) {
        // 这两个目录在 skillhub 装之前不存在 ⇒ **无条件**加进 PATH：
        // 装完 skillhub 后下一次起子进程就能命中（PATH 每次起进程都重算）。
        dirs.push_back(home + "/.local/bin");
        dirs.push_back(home + "/.skillhub");
    }
    std::string out;
    for (const auto& d : dirs) {
        if (d.empty()) continue;
        if (!out.empty()) out.push_back(kPathSep);
        out += d;
    }
    return out;
}

}  // namespace midware::runtime
