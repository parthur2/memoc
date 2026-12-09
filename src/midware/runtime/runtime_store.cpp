// runtime_store.cpp —— 运行时的落盘存取层（激活态 / 版本缓存 / 安装状态 / 目录实况）
#include "runtime_store.h"

#include "support/json_mini.h"
#include "support/path_util.h"
#include "support/text_util.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace midware::runtime {

namespace {

namespace fs = std::filesystem;
using json_mini::Value;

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

/// 读 JSON 文件；读不到或解析失败返回 Null。
Value readJsonFile(const std::string& path) {
    std::string text;
    if (!readTextFile(path, &text) || text.empty()) return Value::makeNull();
    try {
        return json_mini::parse(text);
    } catch (...) {
        return Value::makeNull();
    }
}

/// 写 JSON 文件；失败返回 false。
bool writeJsonFile(const std::string& path, const Value& v) {
    return writeTextFile(path, json_mini::dump(v));
}

/// 列目录下的子目录名（排序后返回；目录不存在返回空；跳过 . 开头的临时目录）。
std::vector<std::string> listSubDirs(const std::string& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::exists(memoc::util::utf8Path(dir), ec)) return out;
    for (const auto& e : fs::directory_iterator(memoc::util::utf8Path(dir), ec)) {
        if (ec) break;
        const std::string name = e.path().filename().string();
        if (!name.empty() && name[0] == '.') continue;
        if (e.is_directory(ec)) out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

RuntimeStore::RuntimeStore(std::string storageRoot, std::string exeDir)
    : storageRoot_(std::move(storageRoot)), exeDir_(std::move(exeDir)) {}

const std::string& RuntimeStore::storageRoot() const {
    return storageRoot_;
}

std::string RuntimeStore::runtimesRoot() const {
    return storageRoot_ + "/runtimes";
}

std::string RuntimeStore::userDir(const std::string& lang, const std::string& ver) const {
    return runtimesRoot() + "/" + lang + "/" + ver;
}

std::string RuntimeStore::builtinRoot() const {
    return exeDir_ + "/runtime";
}

std::string RuntimeStore::builtinDir(const std::string& lang, const std::string& ver) const {
    return builtinRoot() + "/" + lang + "/" + ver;
}

std::string RuntimeStore::shimsDir() const {
    return storageRoot_ + "/shims";
}

std::string RuntimeStore::stateDir() const {
    return storageRoot_ + "/runtime";
}

std::string RuntimeStore::statePath(Scope scope, const std::string& projectPath) const {
    if (scope == Scope::Project && !projectPath.empty()) {
        return projectPath + "/.memoc/runtime.json";
    }
    return stateDir() + "/runtime.json";
}

std::string RuntimeStore::cachePath() const {
    return stateDir() + "/versions.json";
}

std::string RuntimeStore::langsPath() const {
    return stateDir() + "/langs.json";
}

std::string RuntimeStore::installStatePath() const {
    return stateDir() + "/install_state.json";
}

std::map<std::string, std::string> RuntimeStore::readState(Scope scope, const std::string& projectPath) {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    std::map<std::string, std::string> out;
    const Value v = readJsonFile(statePath(scope, projectPath));
    const Value* langs = v.get("langs");
    if (!langs || !langs->isObject()) return out;
    for (const auto& kv : langs->obj) out[kv.first] = kv.second.asString();
    return out;
}

bool RuntimeStore::writeState(Scope scope, const std::string& projectPath,
                              const std::map<std::string, std::string>& st) {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    Value langs = Value::makeObject();
    for (const auto& kv : st) langs.obj[kv.first] = Value::makeString(kv.second);
    Value root = Value::makeObject();
    root.obj["langs"] = langs;
    return writeJsonFile(statePath(scope, projectPath), root);
}

std::vector<std::string> RuntimeStore::readAddedLangs() {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    std::vector<std::string> out;
    const Value v = readJsonFile(langsPath());
    const Value* added = v.get("added");
    if (!added || !added->isArray()) return out;
    for (const auto& item : added->arr) out.push_back(item.asString());
    return out;
}

bool RuntimeStore::addLang(const std::string& id) {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    std::vector<std::string> added = readAddedLangs();
    for (const auto& a : added) {
        if (a == id) return true;
    }
    added.push_back(id);
    Value arr = Value::makeArray();
    for (const auto& a : added) arr.arr.push_back(Value::makeString(a));
    Value root = Value::makeObject();
    root.obj["added"] = arr;
    return writeJsonFile(langsPath(), root);
}

std::map<std::string, std::vector<SeedVersion>> RuntimeStore::readVersionCache() {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    std::map<std::string, std::vector<SeedVersion>> out;
    const Value v = readJsonFile(cachePath());
    if (!v.isObject()) return out;
    for (const auto& kv : v.obj) {
        std::vector<SeedVersion> list;
        if (kv.second.isArray()) {
            for (const auto& item : kv.second.arr) {
                SeedVersion s;
                s.version = item.get("version") ? item.get("version")->asString() : "";
                s.url = item.get("url") ? item.get("url")->asString() : "";
                s.size = item.get("size") ? static_cast<long long>(item.get("size")->asNumber()) : 0;
                s.build = item.get("build") ? item.get("build")->asString() : "";
                s.tag = item.get("tag") ? item.get("tag")->asString() : "";
                if (!s.version.empty()) list.push_back(s);
            }
        }
        out[kv.first] = list;
    }
    return out;
}

bool RuntimeStore::writeVersionCache(const std::map<std::string, std::vector<SeedVersion>>& cache) {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    Value root = Value::makeObject();
    for (const auto& kv : cache) {
        Value arr = Value::makeArray();
        for (const auto& s : kv.second) {
            Value item = Value::makeObject();
            item.obj["version"] = Value::makeString(s.version);
            item.obj["url"] = Value::makeString(s.url);
            item.obj["size"] = Value::makeNumber(static_cast<double>(s.size));
            item.obj["build"] = Value::makeString(s.build);
            item.obj["tag"] = Value::makeString(s.tag);
            arr.arr.push_back(item);
        }
        root.obj[kv.first] = arr;
    }
    return writeJsonFile(cachePath(), root);
}

std::map<std::string, InstallState> RuntimeStore::readInstallStates() {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    std::map<std::string, InstallState> out;
    const Value v = readJsonFile(installStatePath());
    if (!v.isObject()) return out;
    for (const auto& kv : v.obj) {
        InstallState st;
        if (kv.second.isObject()) {
            st.state = kv.second.get("state") ? kv.second.get("state")->asString() : "";
            st.error = kv.second.get("error") ? kv.second.get("error")->asString() : "";
        }
        out[kv.first] = st;
    }
    return out;
}

bool RuntimeStore::writeInstallState(const std::string& key, const InstallState& st) {
    std::lock_guard<std::recursive_mutex> g(ioMu_);
    std::map<std::string, InstallState> all = readInstallStates();
    if (st.state.empty()) {
        all.erase(key);
    } else {
        all[key] = st;
    }
    Value root = Value::makeObject();
    for (const auto& kv : all) {
        Value item = Value::makeObject();
        item.obj["state"] = Value::makeString(kv.second.state);
        item.obj["error"] = Value::makeString(kv.second.error);
        root.obj[kv.first] = item;
    }
    return writeJsonFile(installStatePath(), root);
}

std::vector<std::string> RuntimeStore::listInstalled(const std::string& lang) {
    return listSubDirs(runtimesRoot() + "/" + lang);
}

std::vector<std::string> RuntimeStore::listBuiltin(const std::string& lang) {
    return listSubDirs(builtinRoot() + "/" + lang);
}

long long RuntimeStore::dirSize(const std::string& dir) {
    long long total = 0;
    std::error_code ec;
    const fs::path root = memoc::util::utf8Path(dir);
    if (!fs::exists(root, ec)) return 0;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        std::error_code ec2;
        if (it->is_regular_file(ec2)) {
            const auto sz = it->file_size(ec2);
            if (!ec2) total += static_cast<long long>(sz);
        }
    }
    return total;
}

bool RuntimeStore::removeTree(const std::string& dir) {
    const fs::path root = memoc::util::utf8Path(dir);
    std::error_code ec;
    if (!fs::exists(root, ec)) return true;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        fs::permissions(it->path(), fs::perms::owner_all, fs::perm_options::add, ec);
    }
    ec.clear();
    fs::remove_all(root, ec);
    return !ec;
}

bool RuntimeStore::ensureDir(const std::string& dir) {
    std::error_code ec;
    fs::create_directories(memoc::util::utf8Path(dir), ec);
    return !ec;
}

}  // namespace midware::runtime
