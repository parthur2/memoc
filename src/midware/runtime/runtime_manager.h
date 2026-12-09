// runtime_manager.h —— 运行时管理器：语言目录 / 版本列表 / 安装 / 激活 / 清理
#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "runtime_progress.h"
#include "runtime_types.h"

namespace midware::runtime {

class RuntimeStore;
class EnvRegistry;

/// 解析 adoptium 的 release_names 响应（"jdk-25.0.5+8" ⇒ 版本号 25.0.5 + 构建号 8 + 下载地址）。
/// 参数：def = 语言定义（用它的 archive_url 模板拼下载地址）；body = JSON 响应体。
std::vector<SeedVersion> parseAdoptiumReleaseNames(const LangDef& def, const std::string& body,
                                                    std::string* err);

/// 运行时管理器：把 catalog（语言定义）、本地缓存（版本列表）与磁盘实况（已装版本）合成一份快照。
class RuntimeManager {
public:
    static RuntimeManager& instance();

    /// 初始化（幂等）：storageRoot 决定数据落点；exeDir 决定 catalog 与内置种子的位置。
    bool init(const std::string& storageRoot, const std::string& exeDir);

    /// 语言与版本快照（scope 决定激活态读哪一份）。
    Snapshot list(Scope scope, const std::string& projectPath, std::string* err);

    /// 切换某语言的当前版本（写激活态 + 重写 shim）。
    /// version 是具体版本号（memoc 托管那份）或特殊值 kSystemVersion（系统 PATH 上那一份）。
    bool activate(const std::string& lang, const std::string& version,
                  Scope scope, const std::string& projectPath, std::string* err);

    /// 切换到**本地已装环境**（数字 ID 来自环境登记表）。
    bool activateLocal(const std::string& lang, long long envId,
                       Scope scope, const std::string& projectPath, std::string* err);

    /// 发起安装：走全局下载管理器（tag = runtime:<lang>:<version>），不自己写下载器。
    bool install(const std::string& lang, const std::string& version,
                 std::string* tag, long long* downloadId, std::string* err);

    /// 删除一个已安装版本（内置版本不可删；当前版本不可删）。
    bool remove(const std::string& lang, const std::string& version, std::string* err);

    /// 刷新版本列表（从 catalog 的官方源拉，写本地缓存；不点就不发任何网络请求）。
    /// lang 为空 ⇒ 刷新所有已启用语言；给了 lang ⇒ 只刷新这一门（前端按语言分别刷新）。
    /// uiLang = 界面语言（zh / en）：决定先用哪个版本源（优先级表在 catalog 的 source_priority 段）。
    bool refresh(const std::string& lang, const std::string& uiLang,
                 std::vector<std::string>* updated,
                 std::vector<JobFailure>* failed, std::string* err);

    /// 起一个后台任务刷新版本列表（**立即返回** job id；网络 IO 不占 UI 线程）。
    /// 参数：lang 为空 ⇒ 刷所有已启用语言；给了 ⇒ 只刷这一门；uiLang = 界面语言（决定源优先级）。
    long long startRefresh(const std::string& lang, const std::string& uiLang);

    /// 起一个后台任务扫描本地多版本环境（立即返回 job id；扫盘不占 UI 线程）。
    long long startScanLocal(const std::string& lang);

    /// 起一个后台任务重新探测系统环境（立即返回 job id；起子进程不占 UI 线程）。
    long long startScanSystem(const std::string& lang);

    /// 起一个后台任务删除一个已安装版本（立即返回 job id；删目录树很慢，不占 UI 线程）。
    long long startRemove(const std::string& lang, const std::string& version);

    /// 起一个后台任务清理未使用的已安装版本（立即返回 job id；可能删很多目录树）。
    long long startCleanup();

    /// 重新探测系统里已装的语言环境（lang 为空 ⇒ 全部重探）。
    /// 返回探测结果（lang 为空时按语言 id 索引）。
    std::map<std::string, SystemEnv> scanSystem(const std::string& lang);

    /// 扫描**本地多版本环境**并登记进环境登记表（同一个目录 ⇒ 复用同一个 ID）。
    /// lang 为空 ⇒ 扫所有已启用语言。返回扫到的环境（按语言 id 索引）。
    std::map<std::string, std::vector<LocalEnvRow>> scanLocal(const std::string& lang);

    /// 添加一种语言（catalog 里有、当前列表没有的）。
    bool addLang(const std::string& lang, std::string* err);

    /// 清理未使用（删掉所有非激活的已安装版本）。
    bool cleanup(int* removed, std::string* err);

    /// 某语言当前激活版本的可执行文件绝对路径（没有激活版本 ⇒ 空串）。
    std::string activeBin(const std::string& lang);

    /// 组装子进程环境（PATH + 环境包变量 + skillhub 变量）；每次起子进程前调用。
    void applyEnv(std::map<std::string, std::string>* out);

    /// 写 skillhub 命令 shim 到 shims 目录（cmd.exe 跑不了无扩展名的 bash wrapper）。
    /// 启动期要显式调一次：applyEnv 只在起子进程时才被回调，光等它会漏掉首次启动。
    void writeSkillhubShim();

    /// 内置种子自动激活：没有激活版本的语言 ⇒ 启用它的内置种子（开箱即用）。
    void autoActivateBuiltins();

    /// 环境登记表（数字 ID 的唯一真源）。
    EnvRegistry& envs();

private:
    RuntimeManager() = default;

    /// 合并一行的版本来源（catalog 种子 / 本地缓存 / 已装 / 内置）。
    struct VersionSources {
        const LangDef* def = nullptr;
        std::vector<SeedVersion> cached;
        std::vector<std::string> installed;
        std::vector<std::string> builtin;
        std::string current;
        std::map<std::string, InstallState> installStates;
        std::map<std::string, DownloadProgress> progress;  ///< 下载进度（tag → 摘要）
    };

    std::vector<VersionRow> buildVersions(const VersionSources& src);
    std::map<std::string, VersionRow> mergeVersions(const VersionSources& src);
    std::vector<std::string> enabledLangIds();
    bool writeShim(const LangDef& def, const std::string& version);
    bool removeShim(const LangDef& def);
    std::string resolveRuntimeDir(const LangDef& def, const std::string& version);

    /// 系统环境探测结果（带缓存：探测要起子进程，不能每次列表都跑一遍）。
    SystemEnv systemEnvOf(const LangDef& def);

    /// 激活态解析：语言 id → 该语言激活环境的可执行目录列表（空 = 没激活）。
    /// 读时兼容：旧值是版本字符串 ⇒ 查登记表找对应目录 ⇒ 找不到就按目录补一条。
    std::map<std::string, std::vector<std::string>> activeEnvDirs(Scope scope,
                                                                  const std::string& projectPath);

    /// 激活态里的原始值（语言 id → 版本号 / "system" / 环境数字 ID 的字符串）。
    std::map<std::string, std::string> activeRawState(Scope scope, const std::string& projectPath);

    /// 环境包：激活环境额外注入的环境变量（名 → 值）。
    std::map<std::string, std::string> activeEnvVars(Scope scope, const std::string& projectPath);

    /// 解析某语言的激活环境（原始值 ⇒ 登记表条目）；system / 无激活返回 false。
    /// 兼容旧值：版本字符串 ⇒ 找 memoc 托管的同版本环境 ⇒ 找不到就按目录补登记一条。
    bool resolveActiveEnv(const LangDef& def, const std::string& raw, EnvEntry* out);

    /// 某语言的激活环境目录（读时兼容旧版本字符串；无激活返回空串）。
    std::string activeEnvDir(const LangDef& def, const std::string& raw);

    /// 写激活态（全局 / 项目作用域）。
    bool writeActiveState(const std::string& lang, const std::string& value, Scope scope,
                          const std::string& projectPath, std::string* err);

    /// 回填语言行的激活态（当前版本 / 环境 ID / 来源）。
    void fillActiveState(const LangDef& def, LangRow& row, const std::string& raw);

    /// 某语言的本地环境行（登记表里的本地项；currentEnvId 命中则标 current）。
    std::vector<LocalEnvRow> localEnvRows(const LangDef& def, long long currentEnvId);

    /// 把 applyEnv 注册成全局子进程环境提供者（幂等）。
    void installEnvProvider();

    /// 注册下载监听（幂等）：下载完成 ⇒ 落盘解压 ⇒ 标记已装。
    void ensureListener();
    void onDownloadEvent(long long id, const std::string& tag, const std::string& state,
                         const std::string& filePath, const std::string& error);
    void performInstall(const std::string& lang, const std::string& version,
                        const std::string& archivePath);
    bool promoteDir(const std::string& tmp, const std::string& dest, std::string* err);
    std::string resolveVersionUrl(const LangDef& def, const std::string& version);
    std::string resolveVersionBuild(const LangDef& def, const std::string& version);
    std::vector<std::string> resolveVersionSources(const LangDef& def, const std::string& version,
                                                   const std::string& primaryUrl);
    std::string storageRoot_;
    std::string exeDir_;
    std::unique_ptr<RuntimeStore> store_;
    std::unique_ptr<EnvRegistry> envs_;
    bool listenerReady_ = false;
    std::mutex installMu_;
    std::set<long long> installedDownloads_;
    std::map<std::string, SystemEnv> systemCache_;
    std::mutex systemMu_;
};

}  // namespace midware::runtime
