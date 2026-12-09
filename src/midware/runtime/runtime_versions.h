// runtime_versions.h —— 官方版本源的解析器（格式写在 catalog 里，语言差异不写死在代码）
#pragma once

#include <regex>
#include <set>
#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 正则匹配的内容：有捕获组取第 1 组，否则取整个匹配。
inline std::string regexMatchText(const std::smatch& m) {
    if (m.size() > 1 && m[1].matched) return m[1].str();
    return m.str();
}

/// 扫全文取正则匹配内容（去重、保序）。
inline std::vector<std::string> scanMatches(const std::string& body, const std::string& pattern) {
    std::vector<std::string> out;
    if (pattern.empty()) return out;
    std::regex re(pattern, std::regex::ECMAScript);
    std::set<std::string> seen;
    for (std::sregex_iterator it(body.begin(), body.end(), re), end; it != end; ++it) {
        const std::string s = regexMatchText(*it);
        if (s.empty() || seen.count(s)) continue;
        seen.insert(s);
        out.push_back(s);
    }
    return out;
}

/// 某个字符串是否匹配正则（资产名筛选用）。
inline bool matchPattern(const std::string& text, const std::string& pattern) {
    if (pattern.empty()) return true;
    std::regex re(pattern, std::regex::ECMAScript);
    return std::regex_search(text, re);
}

/// GitHub releases 源：release 的 tag → 显示版本号；按 asset_pattern 选资产（地址 + 体积）。
std::vector<SeedVersion> parseGithubReleaseVersions(const LangDef& def, const std::string& body,
                                                    const EffSource& src, std::string* err);

/// 多级 HTML 目录源：一级目录名 → 版本 id → 下钻找包目录 → 目录里的资产文件。
/// 需要联网逐级抓取（每个版本 2~4 次请求）；层级规则全在 catalog 里（版本目录 / 工具链目录 / 包目录）。
/// assetMirror 非空时用 {tag}=版本目录原名 / {name}=资产文件名 拼地址（否则用列表里的绝对地址）。
std::vector<SeedVersion> fetchHtmlPackageVersions(const LangDef& def, const EffSource& src,
                                                   std::string* err);

/// 取一个源的全部版本（按源的格式解析：json_array / html_links / adoptium / github_release / html_packages）。
/// 失败时回原因码（http_error / github_rate_limit / network_error / bad_format）与可读原因。
SourceFetch fetchSourceVersions(const LangDef& def, const EffSource& src);

/// adoptium 的 release_names 响应 → 版本号 + 构建号 + 下载地址（对外的解析入口）。
std::vector<SeedVersion> parseAdoptiumSource(const LangDef& def, const std::string& body,
                                              std::string* err);

}  // namespace midware::runtime
