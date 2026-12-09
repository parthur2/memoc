// runtime_versions.cpp —— 官方版本源解析：json_array / html_links / adoptium / github_release / html_packages
#include "runtime_versions.h"

#include "support/http_client.h"
#include "support/json_mini.h"
#include "support/url_util.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>

namespace midware::runtime {

namespace {

/// 一个版本目录：id = 捕获到的版本号；url = 目录地址；raw = 目录原名（镜像模板的 {tag}）。
struct VersionDir {
    std::string id;
    std::string url;
    std::string raw;
};

/// 一次 GET 的结果（失败时 body 仍可能有内容：GitHub 限流的 403 正文里写着原因）。
struct HttpGet {
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
};

/// 显示版本号：给了 version_pattern 就从原文里正则抽，否则剥掉前缀。
std::string pickVersion(const LangDef& def, const std::string& raw) {
    if (!def.versionPattern.empty()) {
        const std::vector<std::string> hits = scanMatches(raw, def.versionPattern);
        if (!hits.empty()) return hits.front();
    }
    return stripVersionPrefix(raw, def.versionPrefix);
}

/// 去掉标签与多余空白（锚文本里常有 <span> / <svg>；取不到纯文本就返回空串）。
std::string stripTags(const std::string& s) {
    std::string out;
    bool inTag = false;
    for (const char c : s) {
        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; out += ' '; continue; }
        if (!inTag) out += c;
    }
    const size_t a = out.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return std::string();
    const size_t b = out.find_last_not_of(" \t\r\n");
    return out.substr(a, b - a + 1);
}

/// HTML 里的链接（href + 锚文本）。
/// 🔴 锚文本允许带标签（SourceForge 的目录项是 `<a><svg/><span>名字</span></a>`）；
///    且锚点常**跨行**（`<a …>` 与 `</a>` 不同行 ⇒ ECMAScript 的 `.` 吃不到换行 ⇒ 整条锚被丢掉）。
std::vector<std::pair<std::string, std::string>> htmlLinks(const std::string& body) {
    std::vector<std::pair<std::string, std::string>> out;
    const std::regex re("<a\\b[^>]*href=\"([^\"]+)\"[^>]*>([\\s\\S]*?)</a>", std::regex::ECMAScript);
    for (std::sregex_iterator it(body.begin(), body.end(), re), end; it != end; ++it) {
        const std::smatch& m = *it;
        if (m.size() < 3) continue;
        out.emplace_back(m[1].str(), stripTags(m[2].str()));
    }
    return out;
}

/// URL 的来源部分（scheme://host）；取不到返回空串。
std::string urlOrigin(const std::string& url) {
    const size_t sep = url.find("://");
    if (sep == std::string::npos) return std::string();
    const size_t slash = url.find('/', sep + 3);
    if (slash == std::string::npos) return url;
    return url.substr(0, slash);
}

/// 把目录页里的相对链接拼成绝对地址。
std::string absoluteUrl(const std::string& base, const std::string& href) {
    if (href.rfind("http://", 0) == 0 || href.rfind("https://", 0) == 0) return href;
    if (!href.empty() && href[0] == '/') return urlOrigin(base) + href;
    if (base.empty() || base.back() != '/') return base + "/" + href;
    return base + href;
}

/// 发一次 GET（返回状态码与正文，便于识别限流等具体原因）。
HttpGet httpGet(const std::string& url) {
    HttpGet g;
    agent::http::HttpOptions opt;
    opt.method = "GET";
    opt.accept = "*/*";
    opt.user_agent = "memoc-runtime";
    opt.timeout_sec = 30;
    opt.max_redirects = 5;
    opt.verify_ssl = true;
    const agent::http::Response r = agent::http::request(url, opt);
    g.ok = r.ok;
    g.status = r.status;
    g.body = r.body;
    if (!r.ok) g.error = r.error.empty() ? ("HTTP " + std::to_string(r.status)) : r.error;
    return g;
}

/// 正文里是否提到 GitHub 的未认证限流（403 正文是 JSON，message 里写着 rate limit）。
bool mentionsRateLimit(const std::string& body) {
    std::string low = body;
    for (char& c : low) c = (char)std::tolower((unsigned char)c);
    return low.find("rate limit") != std::string::npos;
}

/// release 的 tag（github_release 用；取不到返回空串）。
std::string releaseTag(const json_mini::Value& rel) {
    const json_mini::Value* t = rel.get("tag_name");
    return t ? t->asString() : std::string();
}

/// 按镜像模板拼资产地址：{tag}=release tag，{name}=资产文件名，{asset_id}=源站资产 id。
/// 参数：tpl = 模板（空 ⇒ 不拼）；tag = release tag；name = 资产文件名；assetId = 源站资产 id。
/// 返回空串 = 不用镜像。
std::string mirrorUrl(const std::string& tpl, const std::string& tag, const std::string& name,
                      long long assetId) {
    if (tpl.empty()) return std::string();
    std::string out = tpl;
    const size_t tpos = out.find("{tag}");
    if (tpos != std::string::npos) out.replace(tpos, 5, tag);
    const size_t npos = out.find("{name}");
    if (npos != std::string::npos) out.replace(npos, 6, name);
    const size_t apos = out.find("{asset_id}");
    if (apos != std::string::npos) out.replace(apos, 10, std::to_string(assetId));
    return out;
}

/// 资产请求头里是否声明了 Accept: application/octet-stream。
/// 🔴 GitHub 资产端点的硬要求：不带这个头，端点回的是 JSON 元数据（206 + application/json）
///    ⇒ 会把 JSON 当二进制下下来。
bool declaresOctetStream(const std::vector<std::pair<std::string, std::string>>& headers) {
    for (const auto& kv : headers) {
        std::string name = kv.first;
        std::string val = kv.second;
        for (char& c : name) c = (char)std::tolower((unsigned char)c);
        for (char& c : val) c = (char)std::tolower((unsigned char)c);
        if (name != "accept") continue;
        if (val.find("application/octet-stream") != std::string::npos) return true;
    }
    return false;
}

/// 从一个 release 里挑资产（按 asset_pattern 匹配资产名）。
/// assetMirror / headers 来自「有效源」：版本源可以覆盖语言级的资产镜像与请求头。
bool pickAsset(const LangDef& def, const std::string& assetMirror,
               const std::vector<std::pair<std::string, std::string>>& headers,
               const json_mini::Value& rel, SeedVersion* out) {
    const json_mini::Value* assets = rel.get("assets");
    if (!assets || !assets->isArray()) return false;
    for (const auto& a : assets->arr) {
        const json_mini::Value* namev = a.get("name");
        const json_mini::Value* urlv = a.get("browser_download_url");
        if (!namev || !urlv) continue;
        const std::string name = namev->asString();
        if (!matchPattern(name, def.assetPattern)) continue;
        out->url = urlv->asString();
        const json_mini::Value* sz = a.get("size");
        if (sz) out->size = static_cast<long long>(sz->asNumber());
        const json_mini::Value* idv = a.get("id");
        out->assetId = idv ? static_cast<long long>(idv->asNumber()) : 0;
        out->tag = releaseTag(rel);
        // 🔴 镜像地址：官方源（GitHub CDN）在部分网络不可达 ⇒ 用镜像模板拼一份。
        const std::string mirrored = mirrorUrl(assetMirror, out->tag, name, out->assetId);
        // 资产 API 端点（{asset_id}）必须配 Accept: application/octet-stream，否则下到的是 JSON 元数据。
        const bool needsAccept = assetMirror.find("{asset_id}") != std::string::npos;
        if (!mirrored.empty() && (!needsAccept || declaresOctetStream(headers))) out->url = mirrored;
        return !out->url.empty();
    }
    return false;
}

/// 目录页里的子目录 href（以 '/' 结尾，排除上级引用）。
std::vector<std::string> subDirHrefs(const std::string& body) {
    std::vector<std::string> out;
    for (const auto& link : htmlLinks(body)) {
        const std::string& href = link.first;
        if (href.empty() || href.back() != '/') continue;
        if (href.find("..") == 0) continue;
        out.push_back(href);
    }
    return out;
}

/// 目录名（href 的最后一段）。
std::string dirNameOf(const std::string& href) {
    std::string h = href;
    while (!h.empty() && h.back() == '/') h.pop_back();
    const size_t slash = h.find_last_of('/');
    return slash == std::string::npos ? h : h.substr(slash + 1);
}

/// 资产文件名：去掉查询串、尾部的 /download（SourceForge 的下载页）与斜杠，取最后一段。
/// 🔴 "/download" 是 9 个字符；按 8 算会让后缀留在文件名里（名字变成 "download"）⇒ 资产正则匹配不上。
std::string fileNameOf(const std::string& href) {
    std::string h = href;
    const size_t q = h.find_first_of("?#");
    if (q != std::string::npos) h.resize(q);
    while (!h.empty() && h.back() == '/') h.pop_back();
    static const std::string kDownload = "/download";
    if (h.size() > kDownload.size() &&
        h.compare(h.size() - kDownload.size(), kDownload.size(), kDownload) == 0) {
        h.resize(h.size() - kDownload.size());
    }
    const size_t slash = h.find_last_of('/');
    return slash == std::string::npos ? h : h.substr(slash + 1);
}

/// 版本目录：目录名匹配 version_dir_pattern（捕获组 = 版本 id）。
/// raw = 目录原名（资产镜像模板的 {tag} 用它：SourceForge 的目录名带编译器版本后缀）。
/// 🔴 目录层**不去重**：同版本号可能有多个套件目录（ucrt / msvcrt），去重会让「第一个目录没有目标资产」的那个版本号整个消失。
std::vector<VersionDir> versionDirs(const std::string& body, const std::string& baseUrl,
                                     const LangDef& def) {
    std::vector<VersionDir> out;
    for (const auto& href : subDirHrefs(body)) {
        const std::string raw = dirNameOf(href);
        const std::vector<std::string> ids = scanMatches(memoc::util::urlDecode(raw), def.versionDirPattern);
        if (ids.empty()) continue;
        out.push_back({ids.front(), absoluteUrl(baseUrl, href), raw});
    }
    return out;
}

/// 下钻找包目录：本层命中 package_dir_pattern 就用它；否则进 kit_dir_pattern 命中的那层再找。
/// package_dir_pattern 为空 ⇒ 版本目录本身就是包目录（根 → 版本目录 → 资产，两层布局）。
std::string findPackageDir(const std::string& dirUrl, const std::string& body, const LangDef& def) {
    if (def.packageDirPattern.empty()) return dirUrl;
    const std::vector<std::string> subs = subDirHrefs(body);
    for (const auto& href : subs) {
        if (matchPattern(memoc::util::urlDecode(dirNameOf(href)), def.packageDirPattern)) {
            return absoluteUrl(dirUrl, href);
        }
    }
    for (const auto& href : subs) {
        if (!matchPattern(memoc::util::urlDecode(dirNameOf(href)), def.kitDirPattern)) continue;
        const std::string kitUrl = absoluteUrl(dirUrl, href);
        const HttpGet kit = httpGet(kitUrl);
        if (!kit.ok || kit.body.empty()) continue;
        for (const auto& sub : subDirHrefs(kit.body)) {
            if (matchPattern(memoc::util::urlDecode(dirNameOf(sub)), def.packageDirPattern)) {
                return absoluteUrl(kitUrl, sub);
            }
        }
    }
    return std::string();
}

/// json_array 源：取数组里每项的版本字段。
std::vector<SeedVersion> parseJsonVersions(const LangDef& def, const std::string& body,
                                           std::string* err) {
    std::vector<SeedVersion> out;
    json_mini::Value root;
    try {
        root = json_mini::parse(body);
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return out;
    }
    const json_mini::Value* arr = nullptr;
    if (root.isArray()) {
        arr = &root;
    } else {
        const json_mini::Value* rel = root.get("releases");
        if (rel && rel->isArray()) arr = rel;
    }
    if (!arr || !arr->isArray()) {
        if (err) *err = "版本源不是数组";
        return out;
    }
    for (const auto& item : arr->arr) {
        const json_mini::Value* fv = item.get(def.versionField);
        if (!fv) continue;
        const std::string raw = fv->asString();
        if (raw.empty()) continue;
        SeedVersion s;
        s.version = stripVersionPrefix(raw, def.versionPrefix);
        s.url = substTemplate(def.archiveUrl, raw, s.version);
        out.push_back(s);
        if (static_cast<int>(out.size()) >= def.limit) break;
    }
    return out;
}

/// html_links 源：按正则从目录索引页里抓版本号。
std::vector<SeedVersion> parseHtmlVersions(const LangDef& def, const std::string& body,
                                           std::string* err) {
    std::vector<SeedVersion> out;
    if (def.versionPattern.empty()) {
        if (err) *err = "缺少 version_pattern";
        return out;
    }
    for (const auto& raw : scanMatches(body, def.versionPattern)) {
        SeedVersion s;
        s.version = stripVersionPrefix(raw, def.versionPrefix);
        s.url = substTemplate(def.archiveUrl, raw, s.version);
        out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [](const SeedVersion& a, const SeedVersion& b) {
        return versionLess(b.version, a.version);
    });
    if (static_cast<int>(out.size()) > def.limit) out.resize(static_cast<size_t>(def.limit));
    return out;
}

/// adoptium 源：release_names 返回 "jdk-25.0.5+8" ⇒ 归一化成显示版本号 "25.0.5" + 构建号 "8"。
std::vector<SeedVersion> parseAdoptiumVersions(const LangDef& def, const std::string& body,
                                               std::string* err) {
    std::vector<SeedVersion> out;
    json_mini::Value root;
    try {
        root = json_mini::parse(body);
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return out;
    }
    const json_mini::Value* rel = root.get("releases");
    if (!rel || !rel->isArray()) {
        if (err) *err = "版本源不是 releases 数组";
        return out;
    }
    for (const auto& item : rel->arr) {
        const std::string raw = item.asString();
        if (raw.empty()) continue;
        std::string num = raw;
        std::string build;
        const size_t plus = num.find('+');
        if (plus != std::string::npos) {
            build = num.substr(plus + 1);
            num = num.substr(0, plus);
        }
        const size_t dash = num.find('-');
        if (dash != std::string::npos && dash > 0) num = num.substr(dash + 1);
        if (num.empty()) continue;
        SeedVersion s;
        s.version = num;
        s.build = build;
        s.url = substTemplate(def.archiveUrl, raw, s.version, s.build);
        out.push_back(s);
        if (static_cast<int>(out.size()) >= def.limit) break;
    }
    return out;
}

}  // namespace

std::vector<SeedVersion> parseAdoptiumSource(const LangDef& def, const std::string& body,
                                              std::string* err) {
    return parseAdoptiumVersions(def, body, err);
}

std::vector<SeedVersion> parseGithubReleaseVersions(const LangDef& def, const std::string& body,
                                                    const EffSource& src, std::string* err) {
    std::vector<SeedVersion> out;
    json_mini::Value root;
    try {
        root = json_mini::parse(body);
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return out;
    }
    if (!root.isArray()) {
        if (err) *err = "版本源不是数组";
        return out;
    }
    for (const auto& rel : root.arr) {
        const std::string field = def.versionField.empty() ? "tag_name" : def.versionField;
        const json_mini::Value* tagv = rel.get(field);
        if (!tagv) continue;
        const std::string ver = pickVersion(def, tagv->asString());
        if (ver.empty()) continue;
        SeedVersion asset;
        if (!pickAsset(def, src.assetMirror, src.downloadHeaders, rel, &asset)) continue;
        asset.version = ver;
        out.push_back(asset);
        if (static_cast<int>(out.size()) >= def.limit) break;
    }
    return out;
}

std::vector<SeedVersion> fetchHtmlPackageVersions(const LangDef& def, const EffSource& src,
                                                   std::string* err) {
    std::vector<SeedVersion> out;
    const HttpGet root = httpGet(src.url);
    if (!root.ok || root.body.empty()) {
        if (err) *err = root.error.empty() ? "版本源取不到内容" : root.error;
        return out;
    }
    std::vector<VersionDir> dirs = versionDirs(root.body, src.url, def);
    std::stable_sort(dirs.begin(), dirs.end(), [](const VersionDir& a, const VersionDir& b) {
        return versionLess(b.id, a.id);
    });
    std::set<std::string> seen;
    for (const auto& dir : dirs) {
        if (static_cast<int>(out.size()) >= def.limit) break;
        if (seen.count(dir.id)) continue;
        const HttpGet dirRes = httpGet(dir.url);
        if (!dirRes.ok || dirRes.body.empty()) continue;
        const std::string pkgUrl = findPackageDir(dir.url, dirRes.body, def);
        if (pkgUrl.empty()) continue;
        std::string pkgBody = dirRes.body;
        if (pkgUrl != dir.url) {
            const HttpGet pkg = httpGet(pkgUrl);
            if (!pkg.ok || pkg.body.empty()) continue;
            pkgBody = pkg.body;
        }
        for (const auto& link : htmlLinks(pkgBody)) {
            const std::string name = fileNameOf(link.first);
            if (!matchPattern(memoc::util::urlDecode(name), def.assetPattern)) continue;
            const std::string ver = pickVersion(def, memoc::util::urlDecode(name));
            if (ver.empty() || seen.count(ver)) continue;
            seen.insert(ver);
            seen.insert(dir.id);
            SeedVersion s;
            s.version = ver;
            s.tag = dir.raw;
            s.url = mirrorUrl(src.assetMirror, dir.raw, name, 0);
            if (s.url.empty()) s.url = absoluteUrl(pkgUrl, link.first);
            out.push_back(s);
            break;
        }
    }
    return out;
}

SourceFetch fetchSourceVersions(const LangDef& def, const EffSource& src) {
    SourceFetch out;
    if (src.url.empty() || src.format.empty() || src.format == "none") {
        out.code = "no_source";
        out.message = "没有配置版本源";
        return out;
    }
    if (src.format == "html_packages") {
        std::string err;
        out.versions = fetchHtmlPackageVersions(def, src, &err);
        if (out.versions.empty()) {
            out.code = "parse_failed";
            out.message = err.empty() ? "没有取到版本" : err;
        }
        return out;
    }
    const HttpGet res = httpGet(src.url);
    if (!res.ok) {
        out.code = mentionsRateLimit(res.body) ? "github_rate_limit" : "http_error";
        out.message = mentionsRateLimit(res.body)
                          ? "GitHub 未认证接口限流（每 IP 每小时 60 次）"
                          : (res.error.empty() ? ("HTTP " + std::to_string(res.status)) : res.error);
        return out;
    }
    std::string err;
    if (src.format == "json_array") out.versions = parseJsonVersions(def, res.body, &err);
    else if (src.format == "html_links") out.versions = parseHtmlVersions(def, res.body, &err);
    else if (src.format == "adoptium") out.versions = parseAdoptiumVersions(def, res.body, &err);
    else if (src.format == "github_release") {
        out.versions = parseGithubReleaseVersions(def, res.body, src, &err);
    } else {
        out.code = "bad_format";
        out.message = "未知的版本源格式：" + src.format;
        return out;
    }
    if (out.versions.empty()) {
        out.code = "parse_failed";
        out.message = err.empty() ? "没有取到版本" : err;
    }
    return out;
}

}  // namespace midware::runtime
