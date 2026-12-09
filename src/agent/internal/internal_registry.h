// internal/internal_registry.h —— 内部机制注册表（按名字存 yaml 定义）
#pragma once

#include <map>
#include <mutex>
#include <string>

#include "internal/internal_def.h"

namespace agent::internal {

// 内部机制注册表：装配期把 yaml 解析结果登记进来，运行期按名字取。
// 新增内部机制 = 加一个 yaml + 写它自己的 cpp + 在装配期登记（会话逻辑不动）。
class InternalRegistry {
public:
    static InternalRegistry& instance();

    // 登记一个机制定义（同名覆盖）
    void registerDef(const InternalDef& def);
    // 按名字取定义；没有 → nullptr
    const InternalDef* find(const std::string& name) const;
    // 加载 yaml 并登记（失败只报错，不抛）
    bool loadFromYaml(const std::string& path, std::string* err);

private:
    InternalRegistry() = default;
    mutable std::mutex mu_;
    std::map<std::string, InternalDef> defs_;
};

}  // namespace agent::internal
