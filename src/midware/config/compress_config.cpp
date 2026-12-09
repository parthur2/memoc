// midware/config/compress_config.cpp —— compress.yaml 的读 / 写 / 恢复默认
#include "compress_config.h"

#include "../_util/midware.h"
#include "../../agent/internal/compress/compress_run.h"
#include "../../agent/internal/internal.h"
#include "support/path_util.h"
#include "support/settings.h"
#include "support/yaml_edit.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace midware::compress_config {

namespace {

// 程序目录（进程内缓存一次；DirU8 每次调用都做一次 W→UTF-8 转码）。
const std::string& exeDir() {
    static const std::string s = DirU8();
    return s;
}

// 内部机制 yaml 所在目录名（<exeDir>/.memoc/agent/）—— 与装配期登记内部机制同口径。
const char* kAgentDirName = "agent";
const char* kCompressFile = "compress.yaml";

std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    std::string out = a;
    if (out.back() != '/' && out.back() != '\\') out += '/';
    out += b;
    return out;
}

// 读整个文件；失败（不存在/打不开）⇒ false。
bool readWholeFile(const std::string& path, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    if (out) *out = ss.str();
    return true;
}

// 写整个文件（覆盖）；失败 ⇒ false。
bool writeWholeFile(const std::string& path, const std::string& text) {
    memoc::util::ensureParentDir(path);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(f);
}

// 复制文件（用于出厂快照 / 恢复默认）。
bool copyFile(const std::string& from, const std::string& to) {
    std::error_code ec;
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
    return !ec;
}

// 出厂快照路径（<compress.yaml>.bak）：首次写入前留一份，restoreDefault() 用它恢复。
std::string backupPath() { return configPath() + ".bak"; }

// 重载内部机制注册表 ⇒ 新模板立即对**之后的每一次压缩**生效（运行中的会话也生效）。
bool reloadRegistry(std::string* err) {
    std::string ierr;
    if (!agent::internal::InternalRegistry::instance().loadFromYaml(configPath(), &ierr)) {
        if (err) *err = "compress.yaml 解析失败（改动没生效）: " + ierr;
        return false;
    }
    return true;
}

}  // namespace

std::string configPath() {
    return joinPath(joinPath(joinPath(exeDir(), agent::kRuntimeConfigDirName), kAgentDirName),
                    kCompressFile);
}

bool readConfig(ConfigView* out, std::string* err) {
    const std::string path = configPath();
    std::string raw;
    if (!readWholeFile(path, &raw)) {
        if (err) *err = "读不到 compress.yaml: " + path;
        return false;
    }
    agent::internal::InternalDef def;
    std::string ierr;
    if (!agent::internal::loadInternalDef(path, &def, &ierr)) {
        if (err) *err = "compress.yaml 解析失败: " + ierr;
        return false;
    }
    ConfigView v;
    v.path = path;
    v.system = def.system;
    v.prompt = def.prompt;
    v.temperature = def.temperature;
    for (const auto& kv : def.params) v.params.emplace_back(kv.first, kv.second);
    // 开关与触发比例：真源 = base_config 的 compress 段（全局配置，不在 yaml 里）。
    const auto policy = agent::internal::compress::readCompressPolicy();
    v.enabled = policy.enabled;
    v.threshold_ratio = static_cast<int>(policy.threshold_ratio * 100.0 + 0.5);
    if (out) *out = std::move(v);
    return true;
}

bool writeConfig(const std::string& system, const std::string& prompt, std::string* err) {
    const std::string path = configPath();
    std::string raw;
    if (!readWholeFile(path, &raw)) {
        if (err) *err = "读不到 compress.yaml: " + path;
        return false;
    }
    std::string next;
    std::string e;
    if (!memoc::util::replaceBlockScalar(raw, "system", system, &next, &e)) {
        if (err) *err = "改 system 段失败: " + e;
        return false;
    }
    std::string next2;
    if (!memoc::util::replaceBlockScalar(next, "prompt", prompt, &next2, &e)) {
        if (err) *err = "改 prompt 段失败: " + e;
        return false;
    }
    // 首次写入前留一份出厂快照（恢复默认用；不覆盖已有快照 ⇒ 快照始终是「出厂那版」）。
    std::error_code ec;
    if (!std::filesystem::exists(backupPath(), ec)) {
        if (!copyFile(path, backupPath())) {
            if (err) *err = "留出厂快照失败（恢复默认将不可用）: " + backupPath();
            return false;
        }
    }
    if (!writeWholeFile(path, next2)) {
        if (err) *err = "写 compress.yaml 失败: " + path;
        return false;
    }
    return reloadRegistry(err);
}

bool restoreDefault(std::string* err) {
    const std::string bak = backupPath();
    std::error_code ec;
    if (!std::filesystem::exists(bak, ec)) {
        if (err) *err = "没有出厂快照可恢复（compress.yaml 还没被本工具改过）";
        return false;
    }
    if (!copyFile(bak, configPath())) {
        if (err) *err = "恢复出厂版本失败: " + configPath();
        return false;
    }
    return reloadRegistry(err);
}

}  // namespace midware::compress_config
