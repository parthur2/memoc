// runtime_envs.cpp —— 环境登记表的落盘与 ID 分配
#include "runtime_envs.h"

#include "support/json_mini.h"
#include "support/path_util.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace midware::runtime {

namespace {

using json_mini::Value;
namespace fs = std::filesystem;

/// 读文本文件（UTF-8 路径安全）；读不到返回 false。
bool readTextFile(const std::string& path, std::string* out) {
    std::ifstream in(memoc::util::utf8Path(path), std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}

/// 写文本文件（自动建父目录）；失败返回 false。
bool writeTextFile(const std::string& path, const std::string& text) {
    const fs::path p = memoc::util::utf8Path(path);
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return out.good();
}

/// 目录归一（统一分隔符 + 去掉尾部分隔符）：比较目录用。
std::string normDir(const std::string& d) {
    std::string out = d;
    for (auto& c : out) {
        if (c == '\\') c = '/';
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

/// 来源字段（字符串 ↔ 枚举）。
const char* sourceName(EnvSource s) {
    return s == EnvSource::Local ? "local" : "memoc";
}

EnvSource sourceOf(const std::string& s) {
    return s == "local" ? EnvSource::Local : EnvSource::Memoc;
}

}  // namespace

EnvRegistry::EnvRegistry(std::string path) : path_(std::move(path)) {}

void EnvRegistry::load() {
    std::lock_guard<std::recursive_mutex> g(mu_);
    envs_.clear();
    std::string text;
    if (!readTextFile(path_, &text) || text.empty()) return;
    Value root;
    try {
        root = json_mini::parse(text);
    } catch (...) {
        return;
    }
    const Value* list = root.get("envs");
    if (!list || !list->isArray()) return;
    for (const auto& item : list->arr) {
        const Value* idv = item.get("id");
        if (!idv) continue;
        EnvEntry e;
        e.id = static_cast<long long>(idv->asNumber());
        if (e.id <= 0) continue;
        e.lang = item.get("lang") ? item.get("lang")->asString() : "";
        e.version = item.get("version") ? item.get("version")->asString() : "";
        e.dir = item.get("dir") ? item.get("dir")->asString() : "";
        e.source = sourceOf(item.get("source") ? item.get("source")->asString() : "memoc");
        e.flavor = item.get("flavor") ? item.get("flavor")->asString() : "";
        e.exePath = item.get("exe_path") ? item.get("exe_path")->asString() : "";
        envs_[e.id] = e;
    }
}

bool EnvRegistry::save() {
    std::lock_guard<std::recursive_mutex> g(mu_);
    Value arr = Value::makeArray();
    for (const auto& kv : envs_) {
        const EnvEntry& e = kv.second;
        Value o = Value::makeObject();
        o.obj["id"] = Value::makeNumber(static_cast<double>(e.id));
        o.obj["lang"] = Value::makeString(e.lang);
        o.obj["version"] = Value::makeString(e.version);
        o.obj["dir"] = Value::makeString(e.dir);
        o.obj["source"] = Value::makeString(sourceName(e.source));
        o.obj["flavor"] = Value::makeString(e.flavor);
        o.obj["exe_path"] = Value::makeString(e.exePath);
        arr.arr.push_back(o);
    }
    Value root = Value::makeObject();
    root.obj["envs"] = arr;
    return writeTextFile(path_, json_mini::dump(root));
}

long long EnvRegistry::ensure(const std::string& lang, const std::string& version,
                              const std::string& dir, EnvSource source,
                              const std::string& flavor, const std::string& exePath) {
    std::lock_guard<std::recursive_mutex> g(mu_);
    const std::string key = normDir(dir);
    if (key.empty()) return 0;
    for (auto& kv : envs_) {
        EnvEntry& e = kv.second;
        if (normDir(e.dir) != key) continue;
        // 同一目录 ⇒ 同一个 ID；补齐后来才知道的信息（版本号 / 家族 / 可执行文件）。
        bool changed = false;
        if (e.version.empty() && !version.empty()) { e.version = version; changed = true; }
        if (e.flavor.empty() && !flavor.empty()) { e.flavor = flavor; changed = true; }
        if (e.lang.empty() && !lang.empty()) { e.lang = lang; changed = true; }
        if (e.exePath.empty() && !exePath.empty()) { e.exePath = exePath; changed = true; }
        if (changed) dirty_ = true;
        return e.id;
    }
    EnvEntry e;
    e.id = nextId();
    e.lang = lang;
    e.version = version;
    e.dir = dir;
    e.source = source;
    e.flavor = flavor;
    e.exePath = exePath;
    envs_[e.id] = e;
    dirty_ = true;
    return e.id;
}

bool EnvRegistry::byId(long long id, EnvEntry* out) const {
    std::lock_guard<std::recursive_mutex> g(mu_);
    const auto it = envs_.find(id);
    if (it == envs_.end()) return false;
    if (out) *out = it->second;
    return true;
}

bool EnvRegistry::byDir(const std::string& dir, EnvEntry* out) const {
    std::lock_guard<std::recursive_mutex> g(mu_);
    const std::string key = normDir(dir);
    for (const auto& kv : envs_) {
        if (normDir(kv.second.dir) == key) {
            if (out) *out = kv.second;
            return true;
        }
    }
    return false;
}

std::vector<EnvEntry> EnvRegistry::localEnvsOf(const std::string& lang) const {
    std::lock_guard<std::recursive_mutex> g(mu_);
    std::vector<EnvEntry> out;
    for (const auto& kv : envs_) {
        const EnvEntry& e = kv.second;
        if (e.lang != lang) continue;
        if (e.source != EnvSource::Local) continue;
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const EnvEntry& a, const EnvEntry& b) {
        if (a.version != b.version) return versionLess(b.version, a.version);
        return a.id < b.id;
    });
    return out;
}

std::map<long long, EnvEntry> EnvRegistry::all() const {
    std::lock_guard<std::recursive_mutex> g(mu_);
    return envs_;
}

long long EnvRegistry::nextId() const {
    std::lock_guard<std::recursive_mutex> g(mu_);
    long long maxId = 0;
    for (const auto& kv : envs_) {
        if (kv.first > maxId) maxId = kv.first;
    }
    return maxId + 1;
}

}  // namespace midware::runtime
