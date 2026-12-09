// internal/internal_registry.cpp —— 内部机制注册表实现
#include "internal/internal_registry.h"

#include "internal/internal_loader.h"

namespace agent::internal {

InternalRegistry& InternalRegistry::instance() {
    static InternalRegistry s;
    return s;
}

void InternalRegistry::registerDef(const InternalDef& def) {
    if (def.name.empty()) return;
    std::lock_guard<std::mutex> lk(mu_);
    defs_[def.name] = def;
}

const InternalDef* InternalRegistry::find(const std::string& name) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = defs_.find(name);
    return it == defs_.end() ? nullptr : &it->second;
}

bool InternalRegistry::loadFromYaml(const std::string& path, std::string* err) {
    InternalDef def;
    if (!loadInternalDef(path, &def, err)) return false;
    registerDef(def);
    return true;
}

}  // namespace agent::internal
