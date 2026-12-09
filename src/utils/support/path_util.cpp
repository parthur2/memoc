// utils/support/path_util.cpp —— 路径工具实现：Windows 分支先转 UTF-16 再构造 path。
#include "support/path_util.h"

#include "support/text_util.h"
#include "support/warn_log.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>

namespace memoc::util {

namespace {

// std::filesystem::path → UTF-8 窄串。Windows 必须走 wstring，否则中文按 ANSI 解码。
std::string toUtf8Path(const std::filesystem::path& pt) {
#ifdef _WIN32
    return wideToUtf8(pt.wstring());
#else
    return pt.string();
#endif
}

}  // namespace

std::filesystem::path utf8Path(const std::string& utf8_path) {
#ifdef _WIN32
    return std::filesystem::path(utf8ToWide(utf8_path));
#else
    return std::filesystem::path(utf8_path);
#endif
}

std::string normalizePath(std::string s) {
    for (auto& c : s) {
        if (c == '\\') c = '/';
    }
    while (s.size() >= 2 && s[0] == '.' && s[1] == '/') s = s.substr(2);
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

std::string baseName(const std::string& path) {
    if (path.empty()) return {};
    const std::filesystem::path p = utf8Path(path);
#ifdef _WIN32
    return wideToUtf8(p.filename().wstring());
#else
    return p.filename().string();
#endif
}

std::string resolvePath(const std::string& p, const std::string& project_dir) {
    if (p.empty() || project_dir.empty()) return p;
    namespace fs = std::filesystem;
    try {
        fs::path pth = utf8Path(p);
        if (pth.is_absolute()) return toUtf8Path(pth);
        return toUtf8Path((utf8Path(project_dir) / pth).lexically_normal());
    } catch (const std::exception& e) {
        logWarn(std::string("resolvePath 异常 path=") + p + " project_dir=" + project_dir + " : " + e.what());
        return p;
    } catch (...) {
        logWarn("resolvePath 未知异常 path=" + p + " project_dir=" + project_dir);
        return p;
    }
}

bool appendFile(const std::string& path, const std::string& text) {
    // 🔴 必须用 utf8Path：Windows 的窄字符路径按 ANSI(GBK) 解码 ⇒ 中文路径会写到乱码文件上。
    std::ofstream f(utf8Path(path), std::ios::app | std::ios::binary);
    if (!f) return false;
    f.write(text.data(), (std::streamsize)text.size());
    return f.good();
}

bool resolveUnderRoot(const std::string& in, const std::string& root,
                      std::string* out, std::string* err) {
    namespace fs = std::filesystem;
    if (in.empty()) {
        if (err) *err = "invalid path: path empty";
        return false;
    }
    std::error_code ec;
    fs::path p = utf8Path(in);
    if (!p.is_absolute() && !root.empty()) p = utf8Path(root) / p;
    if (!p.is_absolute()) p = fs::absolute(p, ec);
    p = fs::weakly_canonical(p, ec);
    // 兜底：不要求路径已存在
    if (ec) p = fs::absolute(utf8Path(in), ec);
    const std::string abs = toUtf8Path(p.lexically_normal());
    if (!root.empty()) {
        fs::path r = utf8Path(root);
        fs::path q = p;
        std::error_code ec1, ec2;
        r = fs::weakly_canonical(r, ec1);
        q = fs::weakly_canonical(q, ec2);
        auto mismatch = std::mismatch(r.begin(), r.end(), q.begin(), q.end());
        const bool under = !ec1 && !ec2 && mismatch.first == r.end();
        if (!under) {
            if (err) {
                *err = "path escapes project_dir: " + abs +
                       " (root=" + toUtf8Path(r) + " resolved=" + toUtf8Path(q);
                if (ec1 || ec2) {
                    *err += " ec=" + std::to_string(ec1.value()) + "/" +
                            std::to_string(ec2.value());
                }
                *err += ")";
            }
            return false;
        }
    }
    if (out) *out = abs;
    return true;
}

std::string relativeUnderRoot(const std::string& abs, const std::string& root) {
    namespace fs = std::filesystem;
    if (abs.empty() || root.empty()) return std::string();
    std::error_code ec;
    fs::path base = fs::weakly_canonical(utf8Path(root), ec);
    fs::path p = fs::weakly_canonical(utf8Path(abs), ec);
    if (ec) {
        base = utf8Path(root).lexically_normal();
        p = utf8Path(abs).lexically_normal();
    }
    const std::string b = toUtf8Path(base);
    const std::string a = toUtf8Path(p);
    if (a.size() <= b.size()) return std::string();
    if (a.compare(0, b.size(), b) != 0) return std::string();
    const std::string tail = a.substr(b.size());
    if (tail.empty() || tail[0] != '/' && tail[0] != '\\') return std::string();
    std::string rel = tail.substr(1);
    for (auto& c : rel) {
        if (c == '\\') c = '/';
    }
    return rel;
}

bool ensureParentDir(const std::string& abs) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path parent = utf8Path(abs).parent_path();
    if (parent.empty()) return true;
    fs::create_directories(parent, ec);
    return !ec;
}

bool fileSizeLines(const std::string& path, long long* bytes, int* lines) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto sz = fs::file_size(utf8Path(path), ec);
    if (ec) return false;
    std::ifstream f(utf8Path(path), std::ios::binary);
    if (!f) return false;
    long long n = 0;
    int line_count = 0;
    char buf[8192];
    bool any = false;
    while (f.read(buf, sizeof(buf)) || f.gcount() > 0) {
        any = true;
        const std::streamsize got = f.gcount();
        for (std::streamsize i = 0; i < got; ++i) {
            if (buf[i] == '\n') { ++n; ++line_count; }
        }
        if (got < (std::streamsize)sizeof(buf)) break;
    }
    // 无换行的单行文件也算 1 行
    if (any && line_count == 0) line_count = 1;
    if (bytes) *bytes = (long long)sz;
    if (lines) *lines = line_count;
    return true;
}

std::string fileLastUpdate(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto ft = fs::last_write_time(utf8Path(path), ec);
    if (ec) return std::string();
    const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    const std::time_t t = std::chrono::system_clock::to_time_t(sctp);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[20];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
    return buf;
}

}  // namespace memoc::util
