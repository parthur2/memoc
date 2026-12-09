// project_bridge_fs.cpp —— 本机文件访问域：按路径读文本（截断到 UTF-8 边界）、按项目枚举目录子项。
// Worker-7:本文件无外部 db include（已剥离旧的 db/db.h）。
#include "project_bridge_internal.h"
#include "../_util/midware_internal.h"
#include "../config/registry_store.h"
#include "../config/agent_config.h"
#include "../_util/text_truncate.h"
#include "../config/ui_config.h"
#include "../exec/desktop_shell.h"  // M9：窗口标题更新（与窗口层解耦的 sink）
#include "../config/session_store.h"  // M11：sweep_now 保留期清扫
#include "../config/provider_store.h" // 模型供应商 / 端点 / 模型库门面（存 registry.db）
#include "../uipc/model_cmd.h"         // 模型管理 12 条命令的**唯一词表**（命令名 / 字段名 / reason）
#include "model_url.h"                 // modelsEndpointOf：聊天端点 → models 端点（纯函数）
#include "support/http_client.h"       // llm_fetch_models 的 GET
#include "support/path_util.h"
#include "support/text_util.h"

#include "support/json_mini.h"   // 真源路径（不走 build/shim 副本，避免同 TU 双份定义）

#include <cmath>
#include <chrono>    // llm_test_chat 的耗时（elapsed_ms）
#include <cstdint>   // intptr_t（ShellExecuteW 的返回值判据）
#include <cstdlib>
#include <cctype>    // std::tolower（文件名大小写无关匹配）
#include <algorithm> // std::sort（cmdListDir 排序目录在前 → 字典序）
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>            // ShellExecuteW
#include <shlobj.h>              // pick_folder：IFileDialog / SHCreateItemFromParsingName
#endif

namespace midware {
// ===================== cmdListDir ====================
// D49：项目浏览工具按需列目录。**只列子项不读内容** —— 内容预览走 read_text_file。
//   入参：{ path?, project_id?, max_entries?, offset? }
//     · path 缺省 + project_id>0 → 取 registry 该项目的 path 作为根（设计稿口径 = 懒加载整个项目根）
//     · path 存在 → 按相对项目根或绝对路径解析（cmdReadTextFile 同款：项目根走相对；否则绝对）
//     · max_entries：限位防爆（默认 2000，上限 20000，0 = 不限但 hard-cap）
//     · offset：分页预留；当前实现恒 0 起，前端按需扩
//   出参：{ path(解析后绝对), entries: [{n, d, s}], total(满足 entries 后未取条数), truncated }
//     · entries 已按 "目录在前 → 字典序" 排好（与所有 UI 树视图一致）
//     · truncated=true 表示「还有未列完的」，前端按需扩展；先报上限让 UI 不卡死
//   错误 reason：
//     · missing_path        path 缺参
//     · not_found           路径不存在
//     · not_directory       路径存在但不是目录
//     · stat_failed         拿不到 metadata（权限等）
//     · project_not_found   project_id 无效
//     · project_missing     project_id 对应的 registry.path 已 missing=1（**仍允许列**，由前端决定）
// 🔴 不递归扫描子目录：用户每展开一级就调一次。**深度**与**广度**都让前端驱动。
// 🔴 软链：std::filesystem::directory_iterator 不 follow 软链（这是 std lib 默认安全口径）。


// read_text_file { project_id?, path, max_bytes? } —— Z5 Composer 的「@ 引用文件」（D17）。
std::string cmdReadTextFile(const Value& a, int reqId) {
    const std::string raw = getStr(a, "path");
    if (raw.empty()) return errRes("read_text_file: 缺 path", reqId);

    std::string base;
    const long long pid = getLL(a, "project_id");
    if (pid > 0) {
        std::string pp;
        bool missing = false;
        if (registry_store::projectPathForReveal(pid, &pp, &missing)) base = pp;
    }
    const std::string abs = memoc::util::resolvePath(raw, base);

    std::error_code ec;
    const std::filesystem::path fp = memoc::util::utf8Path(abs);
    if (!std::filesystem::exists(fp, ec) || ec)
        return errRes("文件不存在：" + raw, reqId, "not_found");
    if (!std::filesystem::is_regular_file(fp, ec) || ec)
        return errRes("不是普通文件（目录 / 设备？）：" + raw, reqId, "not_file");
    const auto sz = std::filesystem::file_size(fp, ec);
    if (ec) return errRes("读不到文件大小：" + raw, reqId, "stat_failed");

    long long cap = getLL(a, "max_bytes");
    if (cap <= 0) cap = 64 * 1024;
    if (cap > 4 * 1024 * 1024) cap = 4 * 1024 * 1024;
    const bool truncated = static_cast<long long>(sz) > cap;

    std::ifstream f(fp, std::ios::binary);
    if (!f) return errRes("打不开文件：" + raw, reqId, "open_failed");
    const long long want = truncated ? (cap + 4) : static_cast<long long>(sz);
    std::string data;
    data.resize(static_cast<std::size_t>(want));
    if (!data.empty()) f.read(data.data(), static_cast<std::streamsize>(data.size()));
    data.resize(static_cast<std::size_t>(f.gcount() < 0 ? 0 : f.gcount()));
    if (truncated && data.size() > static_cast<std::size_t>(cap)) {
        data.resize(midware::detail::utf8BoundaryFloor(data, static_cast<std::size_t>(cap)));
    }

    Value o = obj();
    o.obj["path"]      = str(abs);
    o.obj["text"]      = str(data);
    o.obj["bytes"]     = num(static_cast<long long>(data.size()));
    o.obj["truncated"] = boolean(truncated);
    return okRes(std::move(o), reqId);
}

// 解析待列目录的绝对路径。返回 false = 参数不合法（errCode / errMsg 已填）。
static bool resolveListPath(const Value& a, std::string& abs, bool& projectMissing,
                            std::string& errCode, std::string& errMsg) {
    const std::string raw = getStr(a, "path");
    const long long pid = getLL(a, "project_id");
    std::string base;
    if (pid > 0) {
        std::string pp;
        bool missing = false;
        if (registry_store::projectPathForReveal(pid, &pp, &missing)) {
            base = pp;
            projectMissing = missing;
        }
    }
    if (raw.empty() && pid > 0 && !base.empty()) {
        abs = base;
        return true;
    }
    if (raw.empty()) {
        errCode = "missing_path";
        errMsg = "list_dir: 缺 path（或提供 project_id）";
        return false;
    }
    abs = memoc::util::resolvePath(raw, base);
    return true;
}

struct DirEntryTemp {
    std::string n;
    bool        d;
    long long   s;
};

// 单层收集（不递归：深度与广度都由前端展开驱动），条目数超过 cap 后只计数不再入表。
static void collectDirEntries(const std::filesystem::path& fp, long long cap,
                              std::vector<DirEntryTemp>& out, long long& total, bool& truncated) {
    std::error_code ec;
    std::filesystem::directory_iterator it(
        fp, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::directory_iterator end;
    while (!ec && it != end) {
        const auto& de = *it;
        const std::filesystem::path& p = de.path();
        const bool isDir = de.is_directory(ec);
        long long sz = isDir ? 0 : static_cast<long long>(de.file_size(ec));
        if (ec) sz = 0;
        ++total;
        if (static_cast<long long>(out.size()) < cap) {
            auto u8 = p.filename().u8string();
            std::string nm(reinterpret_cast<const char*>(u8.data()), u8.size());
            if (!nm.empty() && nm != "." && nm != "..") out.push_back({nm, isDir, sz});
        } else {
            truncated = true;
        }
        it.increment(ec);
    }
    std::sort(out.begin(), out.end(), [](const DirEntryTemp& x, const DirEntryTemp& y) {
        if (x.d != y.d) return x.d && !y.d;
        return x.n < y.n;
    });
}

std::string cmdListDir(const Value& a, int reqId) {
    std::string abs, errCode, errMsg;
    bool projectMissing = false;
    if (!resolveListPath(a, abs, projectMissing, errCode, errMsg))
        return errRes(errMsg, reqId, errCode);

    std::error_code ec;
    const std::filesystem::path fp = memoc::util::utf8Path(abs);
    if (!std::filesystem::exists(fp, ec) || ec)
        return errRes("目录不存在：" + abs, reqId, "not_found");
    if (!std::filesystem::is_directory(fp, ec) || ec)
        return errRes("不是目录：" + abs, reqId, "not_directory");

    long long cap = getLL(a, "max_entries");
    if (cap <= 0) cap = 2000;
    if (cap > 20000) cap = 20000;

    std::vector<DirEntryTemp> tmp;
    tmp.reserve(256);
    long long total = 0;
    bool truncated = false;
    collectDirEntries(fp, cap, tmp, total, truncated);

    Value entries = arr();
    for (const auto& e : tmp) {
        Value v = obj();
        v.obj["n"] = str(e.n);
        v.obj["d"] = boolean(e.d);
        v.obj["s"] = num(e.s);
        entries.arr.push_back(std::move(v));
    }
    Value o = obj();
    o.obj["path"]            = str(abs);
    o.obj["entries"]         = std::move(entries);
    o.obj["total"]           = num(total);
    o.obj["truncated"]       = boolean(truncated);
    o.obj["project_missing"] = boolean(projectMissing);
    return okRes(std::move(o), reqId);
}

// ===================== cmdSearchProjectFiles ====================
// search_project_files { project_id?, query, path?, max_results?, max_depth?, skip_dirs? }
//   —— 项目浏览的「**全项目**文件名搜索」（v1.33.0）：递归遍历项目根，文件名（大小写无关）
//      含 query 即命中。搜索范围 = 整个项目（不是「已展开范围」）。
//   出参：{ root, matches:[{p(相对项目根, 正斜杠), n, d, s}], total, truncated, scanned }
//   错误 reason：missing_query / project_not_found / not_directory
// 🔴 默认跳过体量大、与源码无关的目录（node_modules / .git / dist …）—— 否则一次搜索能扫几十万文件。
//   前端可传 skip_dirs 追加/覆盖（同名即跳过）。
namespace {

// 递归搜索时默认跳过的目录名。
const char* kDefaultSkipDirs[] = {
    "node_modules", ".git", ".svn", ".hg", ".idea", ".vscode", ".output",
    "dist", "build", "out", "target", "vendor", "coverage",
    ".next", ".nuxt", ".cache", ".gradle", ".terraform",
    ".venv", "venv", "env", "__pycache__", ".pytest_cache", ".mypy_cache", ".tox",
    "bower_components", "site-packages",
};

std::string lowerAscii(const std::string& s) {
    std::string o = s;
    for (auto& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

std::string u8Of(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// 一个命中项：p = 相对搜索根的路径（正斜杠），n = 文件名，s = 字节数。
struct SearchHit {
    std::string p;
    std::string n;
    long long s = 0;
};

// 遍历栈里的一帧：一个待扫目录 + 它的深度。
struct SearchFrame {
    std::filesystem::path p;
    long long depth = 0;
};

// 命中数达到上限时停止（truncated=true）。
void appendHit(const std::filesystem::path& file, const std::filesystem::path& rootFp,
               const std::string& name, std::vector<SearchHit>* hits) {
    std::error_code rec;
    const auto rel = std::filesystem::relative(file, rootFp, rec);
    const std::string relStr = rec ? name : rel.generic_string();
    long long sz = 0;
    std::error_code sec;
    const auto fsz = std::filesystem::file_size(file, sec);
    if (!sec) sz = static_cast<long long>(fsz);
    hits->push_back({relStr, name, sz});
}

// 命中列表 → JSON 数组：[{p(相对根,正斜杠), n, d, s}]。
Value hitsToJson(const std::vector<SearchHit>& hits) {
    Value matches = arr();
    for (const auto& h : hits) {
        Value v = obj();
        v.obj["p"] = str(h.p);
        v.obj["n"] = str(h.n);
        v.obj["d"] = boolean(false);
        v.obj["s"] = num(h.s);
        matches.arr.push_back(std::move(v));
    }
    return matches;
}

// 主遍历：迭代栈（不递归爆栈）+ 深度上限 + 条数上限。
void walkProject(const std::filesystem::path& rootFp, const std::string& needle,
                 long long cap, long long maxDepth, const std::set<std::string>& skip,
                 std::vector<SearchHit>* hits, long long* scanned, bool* truncated) {
    std::vector<SearchFrame> stack;
    stack.push_back({rootFp, 0});
    while (!stack.empty() && !*truncated) {
        const SearchFrame fr = stack.back();
        stack.pop_back();
        // 先扫这一层，把子目录收集起来（再压栈 ⇒ 深度优先）。
        std::error_code iec;
        std::filesystem::directory_iterator it(
            fr.p, std::filesystem::directory_options::skip_permission_denied, iec);
        const std::filesystem::directory_iterator end;
        while (!iec && it != end) {
            const auto& de = *it;
            bool isDir = de.is_directory(iec);
            if (iec) isDir = false;
            const std::string nm = u8Of(de.path().filename());
            if (isDir) {
                if (fr.depth < maxDepth && !skip.count(nm))
                    stack.push_back({de.path(), fr.depth + 1});
            } else {
                ++(*scanned);
                if (lowerAscii(nm).find(needle) != std::string::npos) {
                    if (static_cast<long long>(hits->size()) < cap) {
                        appendHit(de.path(), rootFp, nm, hits);
                    } else {
                        *truncated = true;
                        break;
                    }
                }
            }
            it.increment(iec);
        }
    }
}

}  // namespace

std::string cmdSearchProjectFiles(const Value& a, int reqId) {
    const std::string q = getStr(a, "query");
    if (q.empty()) return errRes("search_project_files: 缺 query", reqId, "missing_query");

    const long long pid = getLL(a, "project_id");
    std::string base;
    if (pid > 0) {
        std::string pp;
        bool missing = false;
        if (registry_store::projectPathForReveal(pid, &pp, &missing)) base = pp;
    }
    if (base.empty())
        return errRes("search_project_files: 项目不存在或路径为空", reqId, "project_not_found");

    const std::string rawPath = getStr(a, "path");
    const std::string root = rawPath.empty() ? base : memoc::util::resolvePath(rawPath, base);

    std::error_code ec;
    const std::filesystem::path rootFp = memoc::util::utf8Path(root);
    if (!std::filesystem::is_directory(rootFp, ec) || ec)
        return errRes("搜索根不是目录：" + root, reqId, "not_directory");

    long long cap = getLL(a, "max_results");
    if (cap <= 0) cap = 500;
    if (cap > 5000) cap = 5000;
    long long maxDepth = getLL(a, "max_depth");
    if (maxDepth <= 0) maxDepth = 12;
    if (maxDepth > 20) maxDepth = 20;

    std::set<std::string> skip;
    for (const char* d : kDefaultSkipDirs) skip.insert(d);
    for (const auto& s : getStrArr(a, "skip_dirs")) skip.insert(s);

    std::vector<SearchHit> hits;
    hits.reserve(64);
    long long scanned = 0;
    bool truncated = false;
    walkProject(rootFp, lowerAscii(q), cap, maxDepth, skip, &hits, &scanned, &truncated);

    Value matches = hitsToJson(hits);
    Value o = obj();
    o.obj["root"]     = str(root);
    o.obj["matches"]  = std::move(matches);
    o.obj["total"]    = num(static_cast<long long>(hits.size()));
    o.obj["truncated"] = boolean(truncated);
    o.obj["scanned"]  = num(scanned);
    return okRes(std::move(o), reqId);
}

// ===================== cmdRevealPath ====================
// reveal_path { path } —— 在资源管理器中打开**文件所在目录**（文件则同时选中它）。
//   与 reveal_project（打开项目根）同源不同目标：项目浏览里「打开当前文件所在目录」用这条。
std::string cmdRevealPath(const Value& a, int reqId) {
    const std::string raw = getStr(a, "path");
    if (raw.empty()) return errRes("reveal_path: 缺 path", reqId, "missing_path");
    std::error_code ec;
    const std::filesystem::path fp = memoc::util::utf8Path(raw);
    if (!std::filesystem::exists(fp, ec) || ec)
        return errRes("路径不存在：" + raw, reqId, "not_found");
    const bool isDir = std::filesystem::is_directory(fp, ec);
#ifdef _WIN32
    const std::wstring w = memoc::util::utf8ToWide(raw);
    // 文件：explore 会打开所在目录并选中该文件；目录：直接 open。
    HINSTANCE h = ShellExecuteW(nullptr, isDir ? L"open" : L"explore", w.c_str(),
                                nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<intptr_t>(h) <= 32)
        return errRes("打开资源管理器失败", reqId, "shell_failed");
#else
    return errRes("reveal_path 在当前平台未实现", reqId, "unsupported");
#endif
    Value o = obj();
    o.obj["path"] = str(raw);
    o.obj["dir"]  = boolean(isDir);
    return okRes(std::move(o), reqId);
}

// ===================== cmdOpenExternal ====================
// open_external { url } —— 用**系统默认浏览器**打开网址。
//   🔴 只有 markdown 链接的右键菜单会调它（**显式**动作）⇒ 内置浏览器自身的链接仍不可能逃出程序。
std::string cmdOpenExternal(const Value& a, int reqId) {
    const std::string url = getStr(a, "url");
    if (url.empty()) return errRes("open_external: 缺 url", reqId, "missing_url");
    // 只放行能交给系统程序打开的协议（拦掉 javascript: / 自定义协议 / 裸路径）。
    // file:// 是「用默认浏览器打开本地网页」用的（前端把本地 .html 拼成 file:// 再来）。
    const std::string lower = lowerAscii(url);
    const bool allowed = lower.rfind("http://", 0) == 0 || lower.rfind("https://", 0) == 0
        || lower.rfind("mailto:", 0) == 0 || lower.rfind("tel:", 0) == 0
        || lower.rfind("file://", 0) == 0;
    if (!allowed)
        return errRes("open_external: 只允许 http/https/mailto/tel/file 链接", reqId, "unsupported_scheme");
#ifdef _WIN32
    const std::wstring w = memoc::util::utf8ToWide(url);
    HINSTANCE h = ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<intptr_t>(h) <= 32)
        return errRes("用默认浏览器打开失败", reqId, "shell_failed");
#else
    return errRes("open_external 在当前平台未实现", reqId, "unsupported");
#endif
    Value o = obj();
    o.obj["url"] = str(url);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
