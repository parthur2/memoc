// runtime_manager_env.cpp —— 环境登记表接线：激活态解析 / 切本地环境 / 扫本地多版本
#include "runtime_manager.h"

#include "runtime_catalog.h"
#include "runtime_env.h"
#include "runtime_envs.h"
#include "runtime_local.h"
#include "runtime_store.h"
#include "support/path_util.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace midware::runtime {

namespace {

namespace fs = std::filesystem;

/// 字符串是不是纯数字（激活态里的环境 ID 形态）。
bool isAllDigits(const std::string& s) {
    if (s.empty()) return false;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

/// 是不是绝对路径（盘符开头或 / 开头）。
bool isAbsPath(const std::string& p) {
    if (p.empty()) return false;
    if (p[0] == '/' || p[0] == '\\') return true;
    return p.size() >= 2 && p[1] == ':';
}

/// 目录归一（统一分隔符 + 去尾部分隔符）。
std::string normDir(const std::string& d) {
    std::string out = d;
    for (auto& c : out) {
        if (c == '\\') c = '/';
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

/// 展开 %VAR% 占位（只认 %NAME% 形态；未知变量原样保留）。
std::string expandVars(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '%') { out += s[i]; ++i; continue; }
        const size_t end = s.find('%', i + 1);
        if (end == std::string::npos || end == i + 1) { out += s[i]; ++i; continue; }
        const std::string val = envValueOf(s.substr(i + 1, end - i - 1).c_str());
        if (val.empty()) out += s.substr(i, end - i + 1);
        else out += val;
        i = end + 1;
    }
    return out;
}

/// 某个环境目录要进 PATH 的子目录（相对目录展开；"." = 环境目录本身）。
std::vector<std::string> binDirsOf(const LangDef& def, const std::string& dir) {
    std::vector<std::string> out;
    for (const auto& sub : def.binDirs) {
        if (sub.empty()) continue;
        if (sub == ".") out.push_back(normDir(dir));
        else out.push_back(normDir(dir + "/" + sub));
    }
    if (out.empty()) out.push_back(normDir(dir));
    return out;
}

/// 本地环境的可执行文件所在目录（优先用登记的可执行文件路径）。
std::string localExeDirOf(const LangDef& def, const EnvEntry& e) {
    if (!e.exePath.empty()) {
        const fs::path p = memoc::util::utf8Path(e.exePath);
        return normDir(p.parent_path().string());
    }
    const std::string rel = dirOfRelExe(def.localExeRel);
    if (rel.empty()) return normDir(e.dir);
    return normDir(e.dir + "/" + rel);
}

}  // namespace

EnvRegistry& RuntimeManager::envs() {
    return *envs_;
}

std::map<std::string, std::string> RuntimeManager::activeRawState(Scope scope,
                                                                   const std::string& projectPath) {
    std::map<std::string, std::string> out = store_->readState(Scope::Global, std::string());
    if (scope == Scope::Project && !projectPath.empty()) {
        for (const auto& kv : store_->readState(Scope::Project, projectPath)) out[kv.first] = kv.second;
    }
    return out;
}

bool RuntimeManager::resolveActiveEnv(const LangDef& def, const std::string& raw, EnvEntry* out) {
    if (raw.empty() || raw == kSystemVersion) return false;
    if (!envs_) return false;
    // 纯数字 ⇒ 环境登记表的 ID。
    if (isAllDigits(raw)) {
        EnvEntry e;
        if (!envs_->byId(std::strtoll(raw.c_str(), nullptr, 10), &e)) return false;
        if (e.lang != def.id) return false;
        if (out) *out = e;
        return true;
    }
    // 旧值（版本字符串）⇒ 找同语言的 memoc 托管环境。
    for (const auto& kv : envs_->all()) {
        const EnvEntry& e = kv.second;
        if (e.lang != def.id) continue;
        if (e.source != EnvSource::Memoc) continue;
        if (e.version != raw) continue;
        if (out) *out = e;
        return true;
    }
    // 找不到 ⇒ 按「版本号对应的 memoc 目录」补登记一条（老用户升级不失效）。
    const std::string dir = resolveRuntimeDir(def, raw);
    if (dir.empty()) return false;
    const long long id = envs_->ensure(def.id, raw, dir, EnvSource::Memoc, "");
    if (id <= 0) return false;
    envs_->save();
    return envs_->byId(id, out);
}

std::string RuntimeManager::activeEnvDir(const LangDef& def, const std::string& raw) {
    EnvEntry e;
    if (!resolveActiveEnv(def, raw, &e)) return std::string();
    return e.dir;
}

std::map<std::string, std::vector<std::string>> RuntimeManager::activeEnvDirs(
    Scope scope, const std::string& projectPath) {
    std::map<std::string, std::vector<std::string>> out;
    const auto state = activeRawState(scope, projectPath);
    for (const auto& kv : state) {
        const LangDef* def = Catalog::instance().find(kv.first);
        if (!def) continue;
        EnvEntry e;
        if (!resolveActiveEnv(*def, kv.second, &e)) continue;
        std::vector<std::string> dirs;
        if (e.source == EnvSource::Local) {
            // 本地环境：只放它自己的可执行文件目录（memoc 托管那份不进 PATH，避免遮蔽）。
            dirs.push_back(localExeDirOf(*def, e));
        } else {
            dirs = binDirsOf(*def, e.dir);
        }
        out[kv.first] = dirs;
    }
    return out;
}

std::map<std::string, std::string> RuntimeManager::activeEnvVars(Scope scope,
                                                                   const std::string& projectPath) {
    std::map<std::string, std::string> out;
    const auto state = activeRawState(scope, projectPath);
    for (const auto& kv : state) {
        const LangDef* def = Catalog::instance().find(kv.first);
        if (!def || def->envVars.empty()) continue;
        EnvEntry e;
        if (!resolveActiveEnv(*def, kv.second, &e)) continue;
        for (const auto& item : def->envVars) {
            const size_t eq = item.find('=');
            if (eq == std::string::npos) continue;
            const std::string name = item.substr(0, eq);
            const std::string val = expandVars(item.substr(eq + 1));
            if (name.empty() || val.empty()) continue;
            if (isAbsPath(val)) out[name] = val;
            else out[name] = normDir(e.dir + "/" + val);
        }
    }
    return out;
}

bool RuntimeManager::writeActiveState(const std::string& lang, const std::string& value,
                                      Scope scope, const std::string& projectPath,
                                      std::string* err) {
    const bool projectScope = (scope == Scope::Project && !projectPath.empty());
    if (projectScope) {
        auto state = store_->readState(Scope::Project, projectPath);
        state[lang] = value;
        if (!store_->writeState(Scope::Project, projectPath, state)) {
            if (err) *err = "写项目激活态失败";
            return false;
        }
        return true;
    }
    auto state = store_->readState(Scope::Global, std::string());
    state[lang] = value;
    if (!store_->writeState(Scope::Global, std::string(), state)) {
        if (err) *err = "写全局激活态失败";
        return false;
    }
    return true;
}

std::map<std::string, std::vector<LocalEnvRow>> RuntimeManager::scanLocal(const std::string& lang) {
    std::map<std::string, std::vector<LocalEnvRow>> out;
    if (!envs_) return out;
    const auto raw = activeRawState(Scope::Global, std::string());
    for (const auto& id : enabledLangIds()) {
        if (!lang.empty() && id != lang) continue;
        const LangDef* def = Catalog::instance().find(id);
        if (!def) continue;
        const std::vector<LocalEnv> found = scanLocalEnvs(*def, exeDir_);
        std::vector<LocalEnvRow> rows;
        for (const auto& f : found) {
            const long long envId = envs_->ensure(id, f.version, f.dir, EnvSource::Local,
                                                  f.flavor, f.exePath);
            if (envId <= 0) continue;
            LocalEnvRow row;
            row.id = envId;
            row.version = f.version;
            row.dir = f.dir;
            row.exePath = f.exePath;
            row.flavor = f.flavor;
            const auto rit = raw.find(id);
            row.current = (rit != raw.end() && rit->second == std::to_string(envId));
            rows.push_back(row);
        }
        if (!rows.empty()) out[id] = rows;
    }
    envs_->save();
    return out;
}

void RuntimeManager::fillActiveState(const LangDef& def, LangRow& row, const std::string& raw) {
    row.current = raw;
    row.currentEnvId = 0;
    row.currentEnvSource.clear();
    if (raw.empty()) return;
    if (raw == kSystemVersion) {
        row.currentEnvSource = "system";
        return;
    }
    EnvEntry e;
    if (!resolveActiveEnv(def, raw, &e)) return;
    row.currentEnvId = e.id;
    row.currentEnvSource = (e.source == EnvSource::Local) ? "local" : "memoc";
    row.current = e.version;
}

std::vector<LocalEnvRow> RuntimeManager::localEnvRows(const LangDef& def, long long currentEnvId) {
    std::vector<LocalEnvRow> out;
    if (!envs_) return out;
    for (const auto& e : envs_->localEnvsOf(def.id)) {
        LocalEnvRow row;
        row.id = e.id;
        row.version = e.version;
        row.dir = e.dir;
        row.exePath = e.exePath;
        row.flavor = e.flavor;
        row.current = (e.id == currentEnvId);
        out.push_back(row);
    }
    return out;
}

}  // namespace midware::runtime
