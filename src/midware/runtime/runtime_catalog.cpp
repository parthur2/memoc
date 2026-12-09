// runtime_catalog.cpp —— 语言目录（catalog yaml）的读取与解析
#include "runtime_catalog.h"

#include "support/path_util.h"
#include "support/text_util.h"
#include "support/yaml_mini.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace midware::runtime {

namespace {

using agent::YamlValue;

/// 读字符串字段（缺失时用默认值）。
std::string fieldStr(const YamlValue& m, const std::string& key, const std::string& def = "") {
    const YamlValue* v = m.get(key);
    if (!v) return def;
    return v->strOr(def);
}

/// 读整数字段（缺失时用默认值）。
int fieldInt(const YamlValue& m, const std::string& key, int def) {
    const YamlValue* v = m.get(key);
    if (!v) return def;
    return v->intOr(def);
}

/// 读布尔字段（缺失时用默认值）。
bool fieldBool(const YamlValue& m, const std::string& key, bool def) {
    const YamlValue* v = m.get(key);
    if (!v) return def;
    return v->boolOr(def);
}

/// 读整个文件（UTF-8 路径安全）；读不到返回 false。
bool readTextFile(const std::string& path, std::string* out) {
    std::ifstream in(memoc::util::utf8Path(path), std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}

/// 读字符串列表字段（yaml 的 `- item` 数组；缺失时返回空）。
std::vector<std::string> fieldStrList(const YamlValue& m, const std::string& key) {
    std::vector<std::string> out;
    const YamlValue* v = m.get(key);
    if (!v || !v->isArray()) return out;
    for (const auto& item : v->arr) {
        const std::string s = item.strOr(std::string());
        if (!s.empty()) out.push_back(s);
    }
    return out;
}

/// 剥掉 map 键外层的引号（yaml 的 "3.13.14" 键会被解析器连引号一起留下）。
std::string unquoteKey(const std::string& k) {
    if (k.size() >= 2 && ((k.front() == '"' && k.back() == '"') ||
                          (k.front() == '\'' && k.back() == '\''))) {
        return k.substr(1, k.size() - 2);
    }
    return k;
}

/// 读「名: 值」映射字段（yaml 的 map；缺失时返回空）。
std::vector<std::pair<std::string, std::string>> fieldStrMap(const YamlValue& m, const std::string& key) {
    std::vector<std::pair<std::string, std::string>> out;
    const YamlValue* v = m.get(key);
    if (!v || !v->isMap()) return out;
    for (const auto& kv : v->map) {
        const std::string name = unquoteKey(kv.first);
        const std::string val = kv.second.strOr(std::string());
        if (!name.empty() && !val.empty()) out.emplace_back(name, val);
    }
    return out;
}

/// 解析 seed_versions 段（map：版本号 → { url, size }）。
std::vector<SeedVersion> parseSeeds(const YamlValue& lang) {
    std::vector<SeedVersion> out;
    const YamlValue* sv = lang.get("seed_versions");
    if (!sv || !sv->isMap()) return out;
    for (const auto& kv : sv->map) {
        SeedVersion s;
        s.version = unquoteKey(kv.first);
        if (kv.second.isMap()) {
            s.url = fieldStr(kv.second, "url");
            s.size = fieldInt(kv.second, "size", 0);
        }
        out.push_back(s);
    }
    return out;
}

/// 解析 flavors 段（家族名 → 该家族自己的候选根 / 可执行文件 / 深度）。
std::vector<FlavorDef> parseFlavors(const YamlValue& lang) {
    std::vector<FlavorDef> out;
    const YamlValue* fs = lang.get("flavors");
    if (!fs || !fs->isMap()) return out;
    for (const auto& kv : fs->map) {
        if (!kv.second.isMap()) continue;
        FlavorDef f;
        f.name = kv.first;
        f.localRoots = fieldStrList(kv.second, "local_roots");
        f.localExeRel = fieldStr(kv.second, "local_exe_rel");
        f.localDepth = fieldInt(kv.second, "local_depth", 1);
        f.versionFromDir = fieldBool(kv.second, "version_from_dir", false);
        f.systemEnvVars = fieldStrList(kv.second, "system_env_vars");
        out.push_back(f);
    }
    return out;
}

/// 解析 version_sources 段（备用版本源：国内镜像 / 原址；语言设置决定优先级）。
std::vector<VersionSource> parseVersionSources(const YamlValue& lang) {
    std::vector<VersionSource> out;
    const YamlValue* vs = lang.get("version_sources");
    if (!vs || !vs->isMap()) return out;
    for (const auto& kv : vs->map) {
        if (!kv.second.isMap()) continue;
        VersionSource s;
        s.id = kv.first;
        s.url = fieldStr(kv.second, "url");
        s.format = fieldStr(kv.second, "format");
        s.assetMirror = fieldStr(kv.second, "asset_mirror");
        s.mirrorUrls = fieldStrList(kv.second, "mirror_urls");
        s.downloadHeaders = fieldStrMap(kv.second, "download_headers");
        if (s.url.empty()) continue;
        out.push_back(s);
    }
    return out;
}

/// 读数组值本身（yaml 里 `- item` 列表；值不是数组时返回空）。
std::vector<std::string> arrStrList(const YamlValue& v) {
    std::vector<std::string> out;
    if (!v.isArray()) return out;
    for (const auto& item : v.arr) {
        const std::string s = item.strOr(std::string());
        if (!s.empty()) out.push_back(s);
    }
    return out;
}

/// 解析 source_priority 段（界面语言 → 版本源 id 顺序）。
std::map<std::string, std::vector<std::string>> parseSourcePriority(const YamlValue& root) {
    std::map<std::string, std::vector<std::string>> out;
    const YamlValue* sp = root.get("source_priority");
    if (!sp || !sp->isMap()) return out;
    for (const auto& kv : sp->map) {
        const std::vector<std::string> ids = arrStrList(kv.second);
        if (!ids.empty()) out[kv.first] = ids;
    }
    return out;
}

/// 把一段语言定义读成 LangDef（key = 语言 id）。
LangDef parseLang(const std::string& id, const YamlValue& m) {
    LangDef d;
    d.id = id;
    d.name = fieldStr(m, "name", id);
    d.order = fieldInt(m, "order", 100);
    d.defaultEnabled = fieldBool(m, "default_enabled", false);
    d.builtinSeed = fieldBool(m, "builtin_seed", false);
    d.versionsUrl = fieldStr(m, "versions_url");
    d.versionsFormat = fieldStr(m, "versions_format", "none");
    d.versionField = fieldStr(m, "version_field", "version");
    d.versionPattern = fieldStr(m, "version_pattern");
    d.versionPrefix = fieldStr(m, "version_prefix");
    d.limit = fieldInt(m, "limit", 30);
    d.archiveUrl = fieldStr(m, "archive_url");
    d.archiveName = fieldStr(m, "archive_name");
    d.installKind = fieldStr(m, "install_kind", "none");
    d.silentArgs = fieldStr(m, "silent_args");
    d.installLayout = fieldStr(m, "install_layout", "flat");
    d.installSubpath = fieldStr(m, "install_subpath");
    d.assetPattern = fieldStr(m, "asset_pattern");
    d.assetUrlMirror = fieldStr(m, "asset_url_mirror");
    d.mirrorUrls = fieldStrList(m, "mirror_urls");
    d.mirrorBases = fieldStrList(m, "mirror_bases");
    d.downloadHeaders = fieldStrMap(m, "download_headers");
    d.versionDirPattern = fieldStr(m, "version_dir_pattern");
    d.kitDirPattern = fieldStr(m, "kit_dir_pattern");
    d.packageDirPattern = fieldStr(m, "package_dir_pattern");
    d.binRel = fieldStr(m, "bin_rel");
    d.binDirs = fieldStrList(m, "bin_dirs");
    d.aliases = fieldStrList(m, "aliases");
    d.checksumUrl = fieldStr(m, "checksum_url");
    d.versionSources = parseVersionSources(m);
    d.seedVersions = parseSeeds(m);
    d.systemExe = fieldStr(m, "system_exe");
    d.systemArgs = fieldStrList(m, "system_args");
    d.systemVersionRegex = fieldStr(m, "system_version_regex");
    d.systemDirs = fieldStrList(m, "system_dirs");
    d.systemEnvVars = fieldStrList(m, "system_env_vars");
    d.systemVersionFile = fieldStr(m, "system_version_file");
    d.systemVersionFileRegex = fieldStr(m, "system_version_file_regex");
    d.localRoots = fieldStrList(m, "local_roots");
    d.localExeRel = fieldStr(m, "local_exe_rel");
    d.localDepth = fieldInt(m, "local_depth", 1);
    d.localFlavor = fieldStr(m, "local_flavor");
    d.localVersionFromDir = fieldBool(m, "local_version_from_dir", false);
    d.flavors = parseFlavors(m);
    d.envVars = fieldStrList(m, "env_vars");
    return d;
}

}  // namespace

Catalog& Catalog::instance() {
    static Catalog inst;
    return inst;
}

bool Catalog::load(const std::string& exeDir, std::string* err) {
    if (loaded_.load(std::memory_order_acquire)) return true;
    // 🔴 解析期间独占：刷新任务跑在后台线程，UI 线程也可能同时调 load
    //    ⇒ 两个线程同时改 langs_ 就是数据竞争（不是「重复解析」那么无害）。
    std::lock_guard<std::mutex> g(mu_);
    if (loaded_.load(std::memory_order_acquire)) return true;
    const std::string path = exeDir + "/.memoc/runtime_catalog.yaml";
    std::string text;
    if (!readTextFile(path, &text)) {
        if (err) *err = "找不到运行时语言目录：" + path;
        return false;
    }
    if (!parse(text, err)) return false;
    loaded_.store(true, std::memory_order_release);
    return true;
}

bool Catalog::reload(const std::string& exeDir, std::string* err) {
    std::lock_guard<std::mutex> g(mu_);
    loaded_.store(false, std::memory_order_release);
    const std::string path = exeDir + "/.memoc/runtime_catalog.yaml";
    std::string text;
    if (!readTextFile(path, &text)) {
        if (err) *err = "找不到运行时语言目录：" + path;
        return false;
    }
    if (!parse(text, err)) return false;
    loaded_.store(true, std::memory_order_release);
    return true;
}

bool Catalog::loaded() const {
    return loaded_.load(std::memory_order_acquire);
}

const std::vector<LangDef>& Catalog::langs() const {
    return langs_;
}

const LangDef* Catalog::find(const std::string& id) const {
    for (const auto& d : langs_) {
        if (d.id == id) return &d;
    }
    return nullptr;
}

const std::vector<std::string>& Catalog::sourcePriority(const std::string& uiLang) const {
    static const std::vector<std::string> kEmpty;
    const auto it = sourcePriority_.find(uiLang);
    if (it == sourcePriority_.end()) return kEmpty;
    return it->second;
}

bool Catalog::parse(const std::string& text, std::string* err) {
    const YamlValue root = agent::yaml_parse(text);
    const YamlValue* langs = root.get("languages");
    if (!langs || !langs->isMap()) {
        if (err) *err = "runtime_catalog.yaml 缺少 languages 段";
        return false;
    }
    std::vector<LangDef> out;
    for (const auto& kv : langs->map) {
        if (!kv.second.isMap()) continue;
        out.push_back(parseLang(kv.first, kv.second));
    }
    std::sort(out.begin(), out.end(), [](const LangDef& a, const LangDef& b) {
        if (a.order != b.order) return a.order < b.order;
        return a.id < b.id;
    });
    langs_ = std::move(out);
    sourcePriority_ = parseSourcePriority(root);
    return true;
}

}  // namespace midware::runtime
