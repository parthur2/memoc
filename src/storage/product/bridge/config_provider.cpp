// product/bridge/config_provider.cpp —— ConfigProvider 实现
// 缓存的读 / 写;不直连 ConfigStore(避免 infra 拉业务线依赖)。
#include "storage/product/bridge/config_provider.h"

#include <mutex>

namespace agent::storage::product::bridge {

ConfigProvider& ConfigProvider::instance() {
    static ConfigProvider s;
    return s;
}

void ConfigProvider::reset(const BootstrapOptions& opt) {
    std::lock_guard<std::mutex> lk(mtx_);
    opt_ = opt;
    str_cache_.clear();
    int_cache_.clear();
    bool_cache_.clear();
}

void ConfigProvider::cacheInt(const std::string& keypath, const std::string& keyname, int value) {
    std::lock_guard<std::mutex> lk(mtx_);
    int_cache_[makeKey(keypath, keyname)] = value;
}
void ConfigProvider::cacheBool(const std::string& keypath, const std::string& keyname, bool value) {
    std::lock_guard<std::mutex> lk(mtx_);
    bool_cache_[makeKey(keypath, keyname)] = value;
}
void ConfigProvider::cacheStr(const std::string& keypath, const std::string& keyname, const std::string& value) {
    std::lock_guard<std::mutex> lk(mtx_);
    str_cache_[makeKey(keypath, keyname)] = value;
}

int ConfigProvider::getInt(const std::string& keypath, const std::string& keyname, int def) const {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = int_cache_.find(makeKey(keypath, keyname));
    return it == int_cache_.end() ? def : (int)it->second;
}
bool ConfigProvider::getBool(const std::string& keypath, const std::string& keyname, bool def) const {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = bool_cache_.find(makeKey(keypath, keyname));
    return it == bool_cache_.end() ? def : it->second;
}
std::string ConfigProvider::getStr(const std::string& keypath, const std::string& keyname, const std::string& def) const {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = str_cache_.find(makeKey(keypath, keyname));
    return it == str_cache_.end() ? def : it->second;
}

}  // namespace agent::storage::product::bridge
