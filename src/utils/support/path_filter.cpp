// utils/support/path_filter.cpp —— glob 转正则 + 构建产物排除规则。
#include "support/path_filter.h"

#include "support/path_util.h"
#include "support/text_util.h"

#include <cstring>
#include <regex>

namespace memoc::util {

namespace {

// 绝对路径 → 相对 project_dir 的相对路径。p 本身相对或 project_dir 为空时原样返回。
std::string relativeToProject(const std::string& p, const std::string& project_dir) {
    if (project_dir.empty()) return p;
    std::string a = normalizePath(p);
    std::string b = normalizePath(project_dir);
    if (a == b) return ".";
    if (a.size() > b.size() && a.compare(0, b.size(), b) == 0 && a[b.size()] == '/')
        return a.substr(b.size() + 1);
    return a;
}

// glob → ECMAScript 正则：** 等价 .*，* 等价 [^/]*，? 等价 .，其余元字符转义。
std::string globToRegex(const std::string& glob) {
    std::string rx;
    rx.reserve(glob.size() * 2);
    rx += '^';
    for (std::size_t i = 0; i < glob.size(); ++i) {
        char c = glob[i];
        if (c == '*') {
            if (i + 1 < glob.size() && glob[i + 1] == '*') {
                rx += ".*";
                ++i;
            } else {
                rx += "[^/]*";
            }
        } else if (c == '?') {
            rx += '.';
        } else if (c == '.' || c == '(' || c == ')' || c == '[' || c == ']' ||
                   c == '+' || c == '{' || c == '}' || c == '|' || c == '^' ||
                   c == '$' || c == '\\') {
            rx += '\\';
            rx += c;
        } else {
            rx += c;
        }
    }
    rx += '$';
    return rx;
}

const char* const kIgnoredDirs[] = {
    "build", "build-debug", "build-release",
    "release", "debug", "x64", "x86", "win32",
    "cmake-build-debug", "cmake-build-release",
    "out", "dist", "bin", "obj",
    ".git", ".vs", ".idea", ".vscode",
    "node_modules", "venv", ".venv", "__pycache__",
    "cmakefiles", "cmake_install", "temp.in", "tmp.in",
};

const char* const kIgnoredExts[] = {
    ".obj", ".o", ".lo", ".la",
    ".dll", ".exe", ".lib", ".pdb", ".ilk", ".exp", ".def",
    ".cache", ".tmp", ".bak", ".swp", ".swo",
    ".class", ".jar", ".pyo",
    ".pcm", ".gch",
    ".log",
};

// 小写化 + 分隔符归一，供规则表比对。
std::string lowerNormalized(const std::string& p) {
    return toLower(normalizePath(p));
}

}  // namespace

bool matchGlob(const std::string& name, const std::string& pattern) {
    if (pattern.empty()) return false;
    std::string n = lowerNormalized(name);
    std::string effective = toLower(pattern);
    if (effective.compare(0, 3, "**/") != 0 &&
        effective.find('/') == std::string::npos &&
        !effective.empty() && effective[0] == '*') {
        effective = "**/" + effective;
    }
    try {
        std::regex re(globToRegex(effective), std::regex::ECMAScript | std::regex::icase | std::regex::optimize);
        return std::regex_match(n, re);
    } catch (...) {
        return false;
    }
}

bool isDefaultIgnored(const std::string& normalizedPath) {
    std::string p = lowerNormalized(normalizedPath);
    if (p.empty()) return false;
    for (const char* d : kIgnoredDirs) {
        std::size_t n = std::strlen(d);
        if (p == d) return true;
        if (p.size() > n + 1 && p.compare(0, n, d) == 0 && p[n] == '/') return true;
    }
    for (const char* e : kIgnoredExts) {
        std::size_t n = std::strlen(e);
        if (p.size() > n && p.compare(p.size() - n, n, e) == 0) return true;
    }
    return false;
}

bool shouldShowChangedFile(const std::string& path,
                           const std::string& project_dir,
                           const std::vector<std::string>& whitelist) {
    if (path.empty()) return false;
    std::string n = normalizePath(relativeToProject(path, project_dir));
    for (const auto& w : whitelist) {
        if (!w.empty() && matchGlob(n, w)) return true;
    }
    return !isDefaultIgnored(n);
}

}  // namespace memoc::util
