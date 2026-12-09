// builtin/file_dir/dir_scan.cpp —— 目录扫描实现：通配符 / 隐藏过滤 / 深度与条目上限。
#include "infra/tool/builtin/file_dir/dir_scan.h"

#include "support/path_util.h"
#include "support/text_util.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <set>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace agent::infra::builtin::file_dir {

namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
using SortKey = std::wstring;
#else
using SortKey = std::string;
#endif

// path → UTF-8 窄串（Windows 走 wstring，中文名不乱码）。
std::string toUtf8(const fs::path& p) {
#ifdef _WIN32
    return memoc::util::wideToUtf8(p.wstring());
#else
    return p.string();
#endif
}

// 排序键：Windows 用宽串（CompareStringOrdinal 与 cmd 的 dir 实测完全同序）。
SortKey makeSortKey(const std::string& name) {
#ifdef _WIN32
    return memoc::util::utf8ToWide(name);
#else
    return name;
#endif
}

// 比较两个排序键：-1 = a 在前、0 = 同序、1 = b 在前（不区分大小写）。
int compareKeys(const SortKey& a, const SortKey& b) {
#ifdef _WIN32
    const int c = CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
    if (c == CSTR_LESS_THAN) return -1;
    if (c == CSTR_GREATER_THAN) return 1;
    const int c2 = CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, FALSE);
    if (c2 == CSTR_LESS_THAN) return -1;
    if (c2 == CSTR_GREATER_THAN) return 1;
    return 0;
#else
    if (a < b) return -1;
    if (b < a) return 1;
    return 0;
#endif
}

// 按 cmd 的口径排条目（先排键；同序按原下标，保证结果稳定）。
void sortEntries(std::vector<DirEntry>* entries) {
    std::vector<std::pair<SortKey, std::size_t>> keyed;
    keyed.reserve(entries->size());
    for (std::size_t i = 0; i < entries->size(); ++i) {
        keyed.emplace_back(makeSortKey((*entries)[i].name), i);
    }
    std::sort(keyed.begin(), keyed.end(),
              [](const std::pair<SortKey, std::size_t>& a,
                 const std::pair<SortKey, std::size_t>& b) {
                  const int c = compareKeys(a.first, b.first);
                  return c != 0 ? c < 0 : a.second < b.second;
              });
    std::vector<DirEntry> sorted;
    sorted.reserve(entries->size());
    for (const auto& kv : keyed) sorted.push_back((*entries)[kv.second]);
    *entries = std::move(sorted);
}

// ASCII 小写（只处理 A-Z；非 ASCII 字节原样）。
char asciiLower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

// 通配符匹配：* 任意长、? 恰好一个字符（不区分大小写）。
bool globMatch(const std::string& name, const std::string& pat) {
    std::size_t ni = 0;
    std::size_t pi = 0;
    std::size_t star = std::string::npos;
    std::size_t mark = 0;
    while (ni < name.size()) {
        const bool same = pi < pat.size() &&
                          (pat[pi] == '?' || asciiLower(pat[pi]) == asciiLower(name[ni]));
        if (same) {
            ++ni;
            ++pi;
        } else if (pi < pat.size() && pat[pi] == '*') {
            star = pi++;
            mark = ni;
        } else if (star != std::string::npos) {
            pi = star + 1;
            ni = ++mark;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

// 这个条目要不要藏起来（dir 不带 /a 时不显示隐藏与系统文件）。
bool isHidden(const fs::path& p) {
#ifdef _WIN32
    const DWORD attr = GetFileAttributesW(p.wstring().c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    return (attr & FILE_ATTRIBUTE_HIDDEN) || (attr & FILE_ATTRIBUTE_SYSTEM);
#else
    (void)p;
    return false;
#endif
}

// 最后修改时刻（Unix 秒）。Windows 直接读 FILETIME（绝对时间，无时钟换算）。
// 🔴 不能用「ft - file_clock::now() + system_clock::now()」换算：两钟粒度不同（15.6ms），
// 整秒边界会被向下取整掉 1 秒 ⇒ 时间戳少 1 分钟（与 cmd 的 dir 对不上）。
long long mtimeOf(const fs::path& p) {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(p.wstring().c_str(), GetFileExInfoStandard, &fad)) return 0;
    ULARGE_INTEGER u;
    u.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    u.HighPart = fad.ftLastWriteTime.dwHighDateTime;
    return (long long)(u.QuadPart / 10000000ULL) - 11644473600LL;
#else
    std::error_code ec;
    const auto ft = fs::last_write_time(p, ec);
    if (ec) return 0;
    const auto sys = std::chrono::file_clock::to_sys(
        std::chrono::file_clock::time_point(ft.time_since_epoch()));
    return (long long)std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
#endif
}

// 文件字节数。
unsigned long long sizeOf(const fs::path& p) {
    std::error_code ec;
    const auto sz = fs::file_size(p, ec);
    if (ec) return 0;
    return (unsigned long long)sz;
}

// 目录的规范路径（防软链环）；取不到就退回原路径。
std::string canonicalKey(const fs::path& p) {
    std::error_code ec;
    const fs::path c = fs::canonical(p, ec);
    if (ec) return toUtf8(p);
    return toUtf8(c);
}

// 子目录按名排序（cmd 的 dir /s 是按名遍历，不是文件系统返回顺序）。
void sortSubdirs(std::vector<fs::path>* dirs) {
    std::vector<std::pair<SortKey, std::size_t>> keyed;
    keyed.reserve(dirs->size());
    for (std::size_t i = 0; i < dirs->size(); ++i) {
        keyed.emplace_back(makeSortKey(toUtf8((*dirs)[i].filename())), i);
    }
    std::sort(keyed.begin(), keyed.end(),
              [](const std::pair<SortKey, std::size_t>& a,
                 const std::pair<SortKey, std::size_t>& b) {
                  const int c = compareKeys(a.first, b.first);
                  return c != 0 ? c < 0 : a.second < b.second;
              });
    std::vector<fs::path> sorted;
    sorted.reserve(dirs->size());
    for (const auto& kv : keyed) sorted.push_back((*dirs)[kv.second]);
    *dirs = std::move(sorted);
}

// 补 . 与 .. 两条（cmd 的 dir 无通配符时把它们列在最前面）。
void addDotEntries(const fs::path& dir, const ScanOptions& opt, std::vector<DirEntry>* entries) {
    if (!opt.pattern.empty()) return;
    DirEntry dot;
    dot.name = ".";
    dot.is_dir = true;
    dot.mtime = mtimeOf(dir);
    entries->push_back(dot);
    DirEntry dotdot;
    dotdot.name = "..";
    dotdot.is_dir = true;
    dotdot.mtime = mtimeOf(dir.parent_path());
    entries->push_back(dotdot);
}

// 收一个目录的条目（过滤 + 记子目录）。返回 false = 触到条目上限、该停了。
bool collectEntries(const fs::path& dir, const ScanOptions& opt, std::vector<DirEntry>* entries,
                    std::vector<fs::path>* subdirs, long long* emitted) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
        if (ec) break;
        const fs::path p = it->path();
        const std::string name = toUtf8(p.filename());
        std::error_code sec;
        const bool is_dir = fs::is_directory(p, sec);
        if (!opt.pattern.empty() && !globMatch(name, opt.pattern)) continue;
        if (isHidden(p)) continue;
        DirEntry e;
        e.name = name;
        e.is_dir = is_dir;
        e.size = is_dir ? 0 : sizeOf(p);
        e.mtime = mtimeOf(p);
        entries->push_back(e);
        if (is_dir) subdirs->push_back(p);
        ++(*emitted);
        if (opt.max_entries > 0 && *emitted >= opt.max_entries) return false;
    }
    return true;
}

// 一个块里的文件数 / 字节数 / 目录数（含 . 与 ..）。
void countBlock(const DirBlock& b, long long* files, unsigned long long* bytes, long long* dirs) {
    for (const DirEntry& e : b.entries) {
        if (e.is_dir) {
            ++(*dirs);
        } else {
            ++(*files);
            *bytes += e.size;
        }
    }
}

}  // namespace

ScanResult scanDirectory(const std::string& abs_path, const ScanOptions& opt) {
    ScanResult res;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = memoc::util::utf8Path(abs_path);
    if (!fs::is_directory(root, ec)) {
        res.error = "not a directory: " + abs_path;
        return res;
    }
    std::set<std::string> visited;
    std::vector<std::pair<fs::path, int>> stack;
    stack.emplace_back(root, 0);
    long long emitted = 0;
    while (!stack.empty() && !res.truncated) {
        const auto top = stack.back();
        stack.pop_back();
        const fs::path dir = top.first;
        const int depth = top.second;
        if (!visited.insert(canonicalKey(dir)).second) continue;
        DirBlock block;
        block.abs_path = toUtf8(dir);
        addDotEntries(dir, opt, &block.entries);
        std::vector<fs::path> subdirs;
        if (!collectEntries(dir, opt, &block.entries, &subdirs, &emitted)) {
            res.truncated = true;
        }
        sortEntries(&block.entries);
        sortSubdirs(&subdirs);
        countBlock(block, &res.total_files, &res.total_bytes, &res.total_dirs);
        res.blocks.push_back(std::move(block));
        if (!opt.recursive || res.truncated) continue;
        if (opt.max_depth >= 0 && depth >= opt.max_depth) continue;
        for (auto it = subdirs.rbegin(); it != subdirs.rend(); ++it) {
            stack.emplace_back(*it, depth + 1);
        }
    }
    return res;
}

}  // namespace agent::infra::builtin::file_dir
