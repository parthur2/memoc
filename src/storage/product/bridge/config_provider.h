// product/bridge/config_provider.h —— 单例:缓存 BootstrapOptions + agent_config 快照
// 业务方(infra: llm/guard/prompt manager)从这里取,不再直读 ConfigStore。
// 数据驱动:新增 key 不用改代码,bootstrap() cache 一遍即可。
#pragma once

#include <mutex>
#include <string>
#include <unordered_map>

#include "storage/product/bridge/bootstrap/bootstrap_options.h"

namespace agent::storage::product::bridge {

class ConfigProvider {
public:
    static ConfigProvider& instance();

    // 用 opt 重置缓存(bootstrap 期调一次)
    void reset(const BootstrapOptions& opt);

    // 缓存单个值(供 bootstrap 调用);同名覆盖
    void cacheInt(const std::string& keypath, const std::string& keyname, int value);
    void cacheBool(const std::string& keypath, const std::string& keyname, bool value);
    void cacheStr(const std::string& keypath, const std::string& keyname, const std::string& value);

    // 读:有缓存 → 返回缓存;无 → 返回 def
    int         getInt(const std::string& keypath, const std::string& keyname, int def) const;
    bool        getBool(const std::string& keypath, const std::string& keyname, bool def) const;
    std::string getStr(const std::string& keypath, const std::string& keyname, const std::string& def) const;

    // 取快照(诊断用)
    const BootstrapOptions& options() const { return opt_; }

private:
    ConfigProvider() = default;
    ConfigProvider(const ConfigProvider&) = delete;
    ConfigProvider& operator=(const ConfigProvider&) = delete;

    mutable std::mutex mtx_;
    BootstrapOptions opt_;
    std::unordered_map<std::string, std::string> str_cache_;
    std::unordered_map<std::string, long long>   int_cache_;
    std::unordered_map<std::string, bool>       bool_cache_;

    static std::string makeKey(const std::string& kp, const std::string& kn) {
        return kp + "." + kn;
    }
};

}  // namespace agent::storage::product::bridge
