// runtime_sources.cpp —— 版本源排序与合并（语言 → 源优先级的映射表在 catalog 里，代码不写死语言规则）
#include "runtime_sources.h"

#include "runtime_versions.h"

#include <algorithm>
#include <set>

namespace midware::runtime {

namespace {

/// 语言级原址源（versions_url / versions_format / asset_url_mirror / download_headers）。
EffSource originSource(const LangDef& def) {
    EffSource s;
    s.id = "origin";
    s.url = def.versionsUrl;
    s.format = def.versionsFormat;
    s.assetMirror = def.assetUrlMirror;
    s.downloadHeaders = def.downloadHeaders;
    return s;
}

/// catalog 里声明的版本源（键 = 源 id；asset_mirror 为空 ⇒ 用列表里的绝对地址）。
EffSource declaredSource(const VersionSource& vs, const LangDef& def) {
    EffSource s;
    s.id = vs.id;
    s.url = vs.url;
    s.format = vs.format.empty() ? def.versionsFormat : vs.format;
    s.assetMirror = vs.assetMirror;
    s.downloadHeaders = vs.downloadHeaders;
    return s;
}

/// 按优先级表排序（表里没列的源按原顺序垫后）。
std::vector<EffSource> sortByPriority(std::vector<EffSource> srcs,
                                       const std::vector<std::string>& priority) {
    std::stable_sort(srcs.begin(), srcs.end(), [&](const EffSource& a, const EffSource& b) {
        const auto ia = std::find(priority.begin(), priority.end(), a.id);
        const auto ib = std::find(priority.begin(), priority.end(), b.id);
        if (ia == priority.end()) return false;
        if (ib == priority.end()) return true;
        return ia < ib;
    });
    return srcs;
}

/// 合并两批版本（版本号去重，先到者优先保留资产地址）。
void mergeInto(std::vector<SeedVersion>* out, std::set<std::string>* seen,
               const std::vector<SeedVersion>& add) {
    for (const auto& v : add) {
        if (v.version.empty() || seen->count(v.version)) continue;
        seen->insert(v.version);
        out->push_back(v);
    }
}

}  // namespace

std::vector<EffSource> orderedSources(const LangDef& def, const std::vector<std::string>& priority) {
    std::vector<EffSource> srcs;
    for (const auto& vs : def.versionSources) {
        if (vs.url.empty()) continue;
        srcs.push_back(declaredSource(vs, def));
    }
    if (!def.versionsUrl.empty() && def.versionsFormat != "none") srcs.push_back(originSource(def));
    return sortByPriority(srcs, priority);
}

SourceFetch fetchMerged(const LangDef& def, const std::vector<std::string>& priority) {
    SourceFetch out;
    const std::vector<EffSource> srcs = orderedSources(def, priority);
    if (srcs.empty()) {
        out.code = "no_source";
        out.message = "没有配置版本源";
        return out;
    }
    std::set<std::string> seen;
    SourceFetch firstFail;
    for (const auto& src : srcs) {
        const SourceFetch r = fetchSourceVersions(def, src);
        if (r.versions.empty()) {
            if (firstFail.code.empty()) firstFail = r;
            continue;
        }
        mergeInto(&out.versions, &seen, r.versions);
        if (static_cast<int>(out.versions.size()) >= def.limit) break;
    }
    if (out.versions.empty()) {
        out.code = firstFail.code.empty() ? "empty" : firstFail.code;
        out.message = firstFail.message.empty() ? "没有取到版本" : firstFail.message;
        return out;
    }
    std::sort(out.versions.begin(), out.versions.end(),
              [](const SeedVersion& a, const SeedVersion& b) {
                  return versionLess(b.version, a.version);
              });
    if (static_cast<int>(out.versions.size()) > def.limit) {
        out.versions.resize(static_cast<size_t>(def.limit));
    }
    return out;
}

}  // namespace midware::runtime
