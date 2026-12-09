// runtime_store.h —— 运行时的落盘事实：目录布局、激活态、版本缓存、安装状态
#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 运行时的落盘存取层（唯一的磁盘真相；上层不直接碰文件系统）。
class RuntimeStore {
public:
    RuntimeStore(std::string storageRoot, std::string exeDir);

    const std::string& storageRoot() const;
    std::string runtimesRoot() const;
    std::string userDir(const std::string& lang, const std::string& ver) const;
    std::string builtinRoot() const;
    std::string builtinDir(const std::string& lang, const std::string& ver) const;
    std::string shimsDir() const;
    std::string statePath(Scope scope, const std::string& projectPath) const;

    std::map<std::string, std::string> readState(Scope scope, const std::string& projectPath);
    bool writeState(Scope scope, const std::string& projectPath,
                    const std::map<std::string, std::string>& st);

    std::vector<std::string> readAddedLangs();
    bool addLang(const std::string& id);

    std::map<std::string, std::vector<SeedVersion>> readVersionCache();
    bool writeVersionCache(const std::map<std::string, std::vector<SeedVersion>>& cache);

    std::map<std::string, InstallState> readInstallStates();
    bool writeInstallState(const std::string& key, const InstallState& st);

    std::vector<std::string> listInstalled(const std::string& lang);
    std::vector<std::string> listBuiltin(const std::string& lang);
    long long dirSize(const std::string& dir);
    bool removeTree(const std::string& dir);
    bool ensureDir(const std::string& dir);

private:
    std::string stateDir() const;
    std::string cachePath() const;
    std::string langsPath() const;
    std::string installStatePath() const;

    /// 落盘文件互斥锁：刷新 / 扫描跑在后台线程，UI 线程同时在读同一批 JSON
    /// ⇒ 读到写了一半的文件会解析失败（界面凭空少一屏版本）。递归锁：write* 内部会再调 read*。
    mutable std::recursive_mutex ioMu_;
    std::string storageRoot_;
    std::string exeDir_;
};

}  // namespace midware::runtime
