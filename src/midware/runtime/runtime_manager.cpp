// runtime_manager.cpp —— 运行时管理器的快照 / 激活 / 删除 / 添加 / 清理
#include "runtime_manager.h"

#include "runtime_catalog.h"
#include "runtime_env.h"
#include "runtime_envs.h"
#include "runtime_progress.h"
#include "runtime_store.h"
#include "runtime_system.h"
#include "../../utils/process.h"
#include "support/path_util.h"
#include "support/text_util.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>

namespace midware::runtime {

namespace {

/// 读目录里的 .size（安装时写入的字节数；没有 ⇒ 0）。
long long readSizeFile(const std::string& dir) {
    std::ifstream in(memoc::util::utf8Path(dir + "/.size"), std::ios::binary);
    if (!in) return 0;
    long long v = 0;
    in >> v;
    return v;
}

/// 写一个文本文件（自动建父目录）。
bool writeTextFile(const std::string& path, const std::string& text) {
    const std::filesystem::path p = memoc::util::utf8Path(path);
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    return out.good();
}

}  // namespace

RuntimeManager& RuntimeManager::instance() {
    static RuntimeManager inst;
    return inst;
}

bool RuntimeManager::init(const std::string& storageRoot, const std::string& exeDir) {
    if (store_) return true;
    if (storageRoot.empty()) return false;
    storageRoot_ = storageRoot;
    exeDir_ = exeDir;
    store_ = std::make_unique<RuntimeStore>(storageRoot, exeDir);
    envs_ = std::make_unique<EnvRegistry>(storageRoot + "/runtime/envs.json");
    envs_->load();
    std::string cerr;
    Catalog::instance().load(exeDir, &cerr);
    ensureListener();
    installEnvProvider();
    autoActivateBuiltins();
    writeSkillhubShim();
    return true;
}

std::vector<std::string> RuntimeManager::enabledLangIds() {
    std::vector<std::string> out;
    const std::vector<std::string> added = store_->readAddedLangs();
    for (const auto& def : Catalog::instance().langs()) {
        const bool isAdded = std::find(added.begin(), added.end(), def.id) != added.end();
        if (def.defaultEnabled || isAdded) out.push_back(def.id);
    }
    return out;
}

std::string RuntimeManager::resolveRuntimeDir(const LangDef& def, const std::string& version) {
    const std::string userDir = store_->userDir(def.id, version);
    std::error_code ec;
    if (std::filesystem::exists(memoc::util::utf8Path(userDir), ec)) return userDir;
    const std::string built = store_->builtinDir(def.id, version);
    if (std::filesystem::exists(memoc::util::utf8Path(built), ec)) return built;
    return std::string();
}

std::map<std::string, VersionRow> RuntimeManager::mergeVersions(const VersionSources& src) {
    std::map<std::string, VersionRow> merged;
    auto touch = [&](const std::string& v) -> VersionRow& {
        auto it = merged.find(v);
        if (it != merged.end()) return it->second;
        VersionRow r;
        r.version = v;
        r.tag = "runtime:" + src.def->id + ":" + v;
        r.url = substTemplate(src.def->archiveUrl, src.def->versionPrefix + v, v);
        merged[v] = r;
        return merged[v];
    };
    for (const auto& s : src.def->seedVersions) {
        VersionRow& r = touch(s.version);
        if (!s.url.empty()) r.url = s.url;
        r.size = s.size;
    }
    for (const auto& s : src.cached) {
        VersionRow& r = touch(s.version);
        if (!s.url.empty()) r.url = s.url;
    }
    for (const auto& v : src.builtin) {
        VersionRow& r = touch(v);
        r.builtin = true;
        r.installed = true;
        r.dir = store_->builtinDir(src.def->id, v);
    }
    for (const auto& v : src.installed) {
        VersionRow& r = touch(v);
        r.installed = true;
        r.builtin = false;
        r.dir = store_->userDir(src.def->id, v);
    }
    return merged;
}

std::vector<VersionRow> RuntimeManager::buildVersions(const VersionSources& src) {
    std::map<std::string, VersionRow> merged = mergeVersions(src);
    for (auto& kv : merged) {
        VersionRow& r = kv.second;
        r.current = (!src.current.empty() && src.current == r.version);
        const auto it = src.installStates.find(src.def->id + ":" + r.version);
        if (it != src.installStates.end()) {
            r.installState = it->second.state;
            r.installError = it->second.error;
        }
        // 下载进度（后端聚合，界面不再自己按 tag 算）：有活动任务 ⇒ 状态是「下载中」。
        const auto pit = src.progress.find(r.tag);
        if (pit != src.progress.end()) {
            r.installPercent = pit->second.percent;
            if (pit->second.active && r.installState.empty()) r.installState = "downloading";
        }
        if (r.installed) {
            const long long disk = readSizeFile(r.dir);
            r.size = disk > 0 ? disk : r.size;
        } else {
            r.size = 0;
        }
    }
    std::vector<VersionRow> out;
    out.reserve(merged.size());
    for (auto& kv : merged) out.push_back(kv.second);
    std::sort(out.begin(), out.end(), [](const VersionRow& a, const VersionRow& b) {
        return versionLess(b.version, a.version);
    });
    return out;
}

Snapshot RuntimeManager::list(Scope scope, const std::string& projectPath, std::string* err) {
    Snapshot snap;
    snap.scope = (scope == Scope::Project) ? "project" : "global";
    std::string cerr;
    if (!Catalog::instance().load(exeDir_, &cerr)) {
        if (err) *err = cerr;
        return snap;
    }
    const std::vector<std::string> ids = enabledLangIds();
    const auto cache = store_->readVersionCache();
    const auto installStates = store_->readInstallStates();
    const auto progress = downloadProgressMap();
    std::map<std::string, std::string> state = store_->readState(Scope::Global, std::string());
    if (scope == Scope::Project) {
        for (const auto& kv : store_->readState(Scope::Project, projectPath)) state[kv.first] = kv.second;
    }
    for (const auto& id : ids) {
        const LangDef* def = Catalog::instance().find(id);
        if (!def) continue;
        VersionSources src;
        src.def = def;
        const auto cit = cache.find(id);
        if (cit != cache.end()) src.cached = cit->second;
        src.installed = store_->listInstalled(id);
        src.builtin = store_->listBuiltin(id);
        const auto sit = state.find(id);
        const std::string raw = (sit != state.end()) ? sit->second : std::string();
        src.installStates = installStates;
        src.progress = progress;
        LangRow row;
        row.id = def->id;
        row.name = def->name;
        fillActiveState(*def, row, raw);
        src.current = (row.currentEnvSource == "local") ? std::string() : row.current;
        row.versions = buildVersions(src);
        row.system = systemEnvOf(*def);
        row.versionSource = !def->versionsUrl.empty() && def->versionsFormat != "none" &&
                            def->installKind != "none";
        row.localEnvs = localEnvRows(*def, row.currentEnvId);
        snap.languages.push_back(row);
    }
    const std::set<std::string> shown(ids.begin(), ids.end());
    for (const auto& def : Catalog::instance().langs()) {
        if (shown.count(def.id)) continue;
        snap.available.push_back(def);
    }
    return snap;
}

bool RuntimeManager::writeShim(const LangDef& def, const std::string& version) {
    if (def.binRel.empty()) return true;
    const std::string dir = resolveRuntimeDir(def, version);
    if (dir.empty()) return true;
    const std::string exe = dir + "/" + def.binRel;
    if (!store_->ensureDir(store_->shimsDir())) return false;
#ifdef _WIN32
    const std::string body = "@echo off\r\n\"" + exe + "\" %*\r\n";
    if (!writeTextFile(store_->shimsDir() + "/" + def.id + ".cmd", body)) return false;
    for (const auto& alias : def.aliases) {
        if (!writeTextFile(store_->shimsDir() + "/" + alias + ".cmd", body)) return false;
    }
#else
    const std::string body = "#!/bin/sh\nexec \"" + exe + "\" \"$@\"\n";
    if (!writeTextFile(store_->shimsDir() + "/" + def.id, body)) return false;
    for (const auto& alias : def.aliases) {
        if (!writeTextFile(store_->shimsDir() + "/" + alias, body)) return false;
    }
#endif
    return true;
}

bool RuntimeManager::removeShim(const LangDef& def) {
    if (def.binRel.empty()) return true;
    std::error_code ec;
    const std::string dir = store_->shimsDir();
#ifdef _WIN32
    std::filesystem::remove(memoc::util::utf8Path(dir + "/" + def.id + ".cmd"), ec);
    for (const auto& alias : def.aliases) {
        std::filesystem::remove(memoc::util::utf8Path(dir + "/" + alias + ".cmd"), ec);
    }
#else
    std::filesystem::remove(memoc::util::utf8Path(dir + "/" + def.id), ec);
    for (const auto& alias : def.aliases) {
        std::filesystem::remove(memoc::util::utf8Path(dir + "/" + alias), ec);
    }
#endif
    return true;
}

SystemEnv RuntimeManager::systemEnvOf(const LangDef& def) {
    std::lock_guard<std::mutex> lk(systemMu_);
    const auto it = systemCache_.find(def.id);
    if (it != systemCache_.end()) return it->second;
    const SystemEnv env = detectSystemEnv(def, storageRoot_, exeDir_);
    systemCache_[def.id] = env;
    return env;
}

std::map<std::string, SystemEnv> RuntimeManager::scanSystem(const std::string& lang) {
    std::map<std::string, SystemEnv> out;
    const std::vector<std::string> ids = enabledLangIds();
    for (const auto& id : ids) {
        if (!lang.empty() && id != lang) continue;
        const LangDef* def = Catalog::instance().find(id);
        if (!def) continue;
        const SystemEnv env = detectSystemEnv(*def, storageRoot_, exeDir_);
        {
            std::lock_guard<std::mutex> lk(systemMu_);
            systemCache_[id] = env;
        }
        out[id] = env;
    }
    return out;
}

std::string RuntimeManager::activeBin(const std::string& lang) {
    if (!store_) return std::string();
    const LangDef* def = Catalog::instance().find(lang);
    if (!def || def->binRel.empty()) return std::string();
    const auto state = store_->readState(Scope::Global, std::string());
    const auto it = state.find(lang);
    if (it == state.end() || it->second.empty()) return std::string();
    EnvEntry e;
    if (!resolveActiveEnv(*def, it->second, &e)) return std::string();
    if (e.source == EnvSource::Local) {
        if (!e.exePath.empty()) return e.exePath;
        return e.dir + "/" + def->localExeRel;
    }
    return e.dir + "/" + def->binRel;
}

void RuntimeManager::autoActivateBuiltins() {
    auto state = store_->readState(Scope::Global, std::string());
    bool changed = false;
    for (const auto& def : Catalog::instance().langs()) {
        if (state.count(def.id)) continue;
        const std::vector<std::string> builtins = store_->listBuiltin(def.id);
        if (builtins.empty()) continue;
        std::string best = builtins.front();
        for (const auto& v : builtins) {
            if (versionLess(best, v)) best = v;
        }
        // 内置种子也登记进环境登记表 ⇒ 激活态存数字 ID。
        std::string value = best;
        const std::string dir = store_->builtinDir(def.id, best);
        if (envs_) {
            const long long id = envs_->ensure(def.id, best, dir, EnvSource::Memoc, "");
            if (id > 0) {
                envs_->save();
                value = std::to_string(id);
            }
        }
        state[def.id] = value;
        writeShim(def, best);
        changed = true;
    }
    if (changed) store_->writeState(Scope::Global, std::string(), state);
}

void RuntimeManager::writeSkillhubShim() {
    const std::string home = userHomeDir();
    if (home.empty()) return;
    const std::string cli = home + "/.local/bin/skillhub";
    std::error_code ec;
    if (!std::filesystem::exists(memoc::util::utf8Path(cli), ec)) return;
    const std::string dir = store_->shimsDir();
    if (dir.empty()) return;
#ifdef _WIN32
    const std::string shim = dir + "/skillhub.cmd";
    if (std::filesystem::exists(memoc::util::utf8Path(shim), ec)) return;
    writeTextFile(shim, "@echo off\r\nbash \"" + cli + "\" %*\r\n");
#else
    const std::string shim = dir + "/skillhub";
    if (std::filesystem::exists(memoc::util::utf8Path(shim), ec)) return;
    writeTextFile(shim, "#!/bin/sh\nexec bash \"$HOME/.local/bin/skillhub\" \"$@\"\n");
#endif
}

void RuntimeManager::applyEnv(std::map<std::string, std::string>* out) {
    if (!out || !store_) return;
    // 只交「memoc 自己的段」：系统 PATH 由 proc 层从父进程环境取并前置合并
    // （子进程 PATH 必须 ⊇ 父进程 PATH，runtime 注入只做加法）。
    (*out)[proc::kEnvPathPrepend] = runtimePathPrefix(storageRoot_, exeDir_, activeEnvDirs(Scope::Global, std::string()));
    // 环境包：激活环境额外注入的环境变量（如 java 的 JAVA_HOME、rust 的 CARGO_HOME）。
    for (const auto& kv : activeEnvVars(Scope::Global, std::string())) (*out)[kv.first] = kv.second;
    (*out)["SKILLHUB_CALLER"] = "memoc";
    (*out)["MEMOC_SKILLS_DIR"] = skillsDirOf(storageRoot_);
    // 🔴 中文 Windows 的默认编码是 GBK：Python 子进程 print 非 ASCII（skillhub 最后一行 print ✓）
    //    会 UnicodeEncodeError 崩掉 ⇒ 退出码 1，但技能其实已经装上了（界面据此误报失败）。
    //    强制 Python 用 UTF-8 输出，顺带避免所有 Python 工具在 GBK 管道下输出乱码。
    (*out)["PYTHONIOENCODING"] = "utf-8";
    (*out)["PYTHONUTF8"] = "1";
    writeSkillhubShim();
}

void RuntimeManager::installEnvProvider() {
    proc::SetEnvProvider([this](std::map<std::string, std::string>* out) { applyEnv(out); });
}

bool RuntimeManager::activate(const std::string& lang, const std::string& version,
                              Scope scope, const std::string& projectPath, std::string* err) {
    const LangDef* def = Catalog::instance().find(lang);
    if (!def) {
        if (err) *err = "未知语言：" + lang;
        return false;
    }
    // 🔴 version = system ⇒ 这一门语言改用**系统已装的环境**：
    //    不写 shim（shim 会把命令钉到 memoc 托管的那份），memoc 的目录也不再前置到 PATH。
    const bool useSystem = (version == kSystemVersion);
    if (useSystem) {
        const SystemEnv env = systemEnvOf(*def);
        if (!env.found) {
            if (err) *err = "系统里没有找到 " + (def->systemExe.empty() ? def->name : def->systemExe);
            return false;
        }
        if (!writeActiveState(lang, kSystemVersion, scope, projectPath, err)) return false;
        return removeShim(*def);
    }
    const std::string dir = resolveRuntimeDir(*def, version);
    if (dir.empty()) {
        if (err) *err = lang + " " + version + " 未安装";
        return false;
    }
    // memoc 托管的那份先登记进环境登记表 ⇒ 激活态存数字 ID（老的版本字符串写法照样认）。
    long long envId = 0;
    if (envs_) {
        envId = envs_->ensure(lang, version, dir, EnvSource::Memoc, "");
        if (envId > 0) envs_->save();
    }
    const std::string value = (envId > 0) ? std::to_string(envId) : version;
    if (!writeActiveState(lang, value, scope, projectPath, err)) return false;
    return writeShim(*def, version);
}

bool RuntimeManager::activateLocal(const std::string& lang, long long envId, Scope scope,
                                   const std::string& projectPath, std::string* err) {
    const LangDef* def = Catalog::instance().find(lang);
    if (!def) {
        if (err) *err = "未知语言：" + lang;
        return false;
    }
    if (!envs_) {
        if (err) *err = "环境登记表还没初始化";
        return false;
    }
    EnvEntry e;
    if (!envs_->byId(envId, &e) || e.lang != lang) {
        if (err) *err = "环境 ID " + std::to_string(envId) + " 不属于 " + lang;
        return false;
    }
    if (e.source != EnvSource::Local) {
        if (err) *err = "该环境不是本地环境，请用版本号切换";
        return false;
    }
    if (!writeActiveState(lang, std::to_string(e.id), scope, projectPath, err)) return false;
    // 本地环境不是 memoc 托管目录 ⇒ 不写 shim（shim 会指向不存在的路径）。
    removeShim(*def);
    return true;
}

bool RuntimeManager::remove(const std::string& lang, const std::string& version, std::string* err) {
    const LangDef* def = Catalog::instance().find(lang);
    if (!def) {
        if (err) *err = "未知语言：" + lang;
        return false;
    }
    const std::vector<std::string> builtin = store_->listBuiltin(lang);
    if (std::find(builtin.begin(), builtin.end(), version) != builtin.end()) {
        if (err) *err = "内置版本不能删除";
        return false;
    }
    const auto state = store_->readState(Scope::Global, std::string());
    const auto it = state.find(lang);
    if (it != state.end() && !it->second.empty()) {
        // 激活态现在是数字 ID ⇒ 按登记表反查它是不是就是这一版。
        EnvEntry e;
        const bool found = resolveActiveEnv(*def, it->second, &e);
        const bool isCurrent = found ? (e.version == version && e.source == EnvSource::Memoc)
                                     : (it->second == version);
        if (isCurrent) {
            if (err) *err = "当前版本不能删除，请先切换到其它版本";
            return false;
        }
    }
    if (!store_->removeTree(store_->userDir(lang, version))) {
        if (err) *err = "删除失败";
        return false;
    }
    return true;
}

bool RuntimeManager::addLang(const std::string& lang, std::string* err) {
    if (!Catalog::instance().find(lang)) {
        if (err) *err = "目录里没有这种语言：" + lang;
        return false;
    }
    if (!store_->addLang(lang)) {
        if (err) *err = "写语言列表失败";
        return false;
    }
    return true;
}

bool RuntimeManager::cleanup(int* removed, std::string* err) {
    const auto state = store_->readState(Scope::Global, std::string());
    const auto installStates = store_->readInstallStates();
    int n = 0;
    for (const auto& def : Catalog::instance().langs()) {
        const auto sit = state.find(def.id);
        // 🔴 激活态 = system ⇒ 这一门语言用的是系统环境：memoc 托管的版本**一个都不删**
        //    （用户可能只是临时切到系统环境，还要切回来）。
        if (sit != state.end() && sit->second == kSystemVersion) continue;
        // 🔴 激活态 = 本地环境 ID ⇒ 同样**一个都不删**（切到本地不代表不要托管那份）。
        if (sit != state.end() && !sit->second.empty() && sit->second != kSystemVersion) {
            EnvEntry e;
            if (resolveActiveEnv(def, sit->second, &e) && e.source == EnvSource::Local) continue;
        }
        for (const auto& v : store_->listInstalled(def.id)) {
            if (sit != state.end() && !sit->second.empty()) {
                EnvEntry e;
                const bool found = resolveActiveEnv(def, sit->second, &e);
                const bool isCurrent = found ? (e.version == v && e.source == EnvSource::Memoc)
                                             : (sit->second == v);
                if (isCurrent) continue;
            }
            const auto it = installStates.find(def.id + ":" + v);
            if (it != installStates.end() && it->second.state == "installing") continue;
            if (store_->removeTree(store_->userDir(def.id, v))) n += 1;
        }
    }
    if (removed) *removed = n;
    return true;
}

}  // namespace midware::runtime
