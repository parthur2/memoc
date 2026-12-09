// runtime_envs.h —— 环境登记表：已装环境（memoc 托管 / 本地已装）与数字 ID 的唯一真源。
// ID 按**环境目录**唯一：版本号会重复（不同来源可能是同一版本号），目录天然唯一。
#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "runtime_types.h"

namespace midware::runtime {

/// 环境登记表：一条环境 = 一个目录 = 一个数字 ID；激活态只存 ID。
class EnvRegistry {
public:
    EnvRegistry(std::string path);

    /// 读登记表（幂等；文件不存在 ⇒ 空表）。
    void load();

    /// 登记一个环境：目录相同 ⇒ 复用已有 ID；否则分配新 ID。
    /// 返回该环境的 ID（失败返回 0）。
    /// 参数：exePath = 可执行文件绝对路径（本地环境有值；memoc 托管的可空）。
    long long ensure(const std::string& lang, const std::string& version,
                     const std::string& dir, EnvSource source, const std::string& flavor,
                     const std::string& exePath = "");

    /// 写登记表（落盘）。
    bool save();

    /// 按 ID 查环境；查不到返回 false。out 拿到的是**拷贝**（不受并发写影响）。
    bool byId(long long id, EnvEntry* out) const;

    /// 按目录查环境；查不到返回 false。out 拿到的是拷贝。
    bool byDir(const std::string& dir, EnvEntry* out) const;

    /// 某语言的全部本地环境（按版本号降序）。
    std::vector<EnvEntry> localEnvsOf(const std::string& lang) const;

    /// 全部环境（拷贝）。
    std::map<long long, EnvEntry> all() const;

    /// 下一个可用 ID（不落盘，只算）。
    long long nextId() const;

private:
    /// 表内互斥锁：扫描本地环境跑在后台线程，UI 线程同时在读这张表。
    mutable std::recursive_mutex mu_;
    std::string path_;
    std::map<long long, EnvEntry> envs_;
    bool dirty_ = false;
};

}  // namespace midware::runtime
