// runtime_manager_refresh.cpp —— 版本列表刷新：按界面语言选源（优先级表在 catalog 里），逐源合并后写本地缓存
#include "runtime_manager.h"

#include "runtime_catalog.h"
#include "runtime_sources.h"
#include "runtime_store.h"
#include "runtime_versions.h"

#include <string>
#include <vector>

namespace midware::runtime {

std::vector<SeedVersion> parseAdoptiumReleaseNames(const LangDef& def, const std::string& body,
                                                    std::string* err) {
    return parseAdoptiumSource(def, body, err);
}

namespace {

/// 这门语言有没有可刷的版本源（语言级原址源，或 catalog 里声明的备用源）。
bool hasVersionSource(const LangDef& def) {
    if (!def.versionsUrl.empty() && def.versionsFormat != "none") return true;
    for (const auto& vs : def.versionSources) {
        if (!vs.url.empty()) return true;
    }
    return false;
}

}  // namespace

bool RuntimeManager::refresh(const std::string& lang, const std::string& uiLang,
                             std::vector<std::string>* updated,
                             std::vector<JobFailure>* failed, std::string* err) {
    std::string cerr;
    if (!Catalog::instance().load(exeDir_, &cerr)) {
        if (err) *err = cerr;
        return false;
    }
    // 🔴 语言只决定「先用哪个源」：优先级表在 catalog 的 source_priority 段（数据驱动）。
    const std::vector<std::string> priority = Catalog::instance().sourcePriority(uiLang);
    auto cache = store_->readVersionCache();
    for (const auto& id : enabledLangIds()) {
        // 🔴 按语言刷新：给了 lang 就只刷这一门（前端每个语言页签各有一个刷新按钮）。
        if (!lang.empty() && id != lang) continue;
        const LangDef* def = Catalog::instance().find(id);
        if (!def || def->installKind == "none" || !hasVersionSource(*def)) continue;
        const SourceFetch res = fetchMerged(*def, priority);
        if (res.versions.empty()) {
            // 全部源都没取到 ⇒ 记失败原因，**保留旧缓存**（不清空界面上的版本列表）。
            if (failed) failed->push_back({id, res.code, res.message});
            continue;
        }
        cache[id] = res.versions;
        if (updated) updated->push_back(id);
    }
    if (!store_->writeVersionCache(cache)) {
        if (err) *err = "写版本缓存失败";
        return false;
    }
    return true;
}

}  // namespace midware::runtime
