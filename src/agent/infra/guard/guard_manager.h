// infra/guard/guard_manager.h —— GuardManager(文本 + 工具循环检测)
#pragma once

#include <memory>
#include <string>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/guard_types.h"  // GuardCategory / GuardInput 放 entity 层(向后兼容 include)

namespace agent::infra {

// GuardCategory / GuardInput 类型定义见 infra/entity/guard_types.h
// Verdict 仍放 manager(是 GuardManager 的内部返回类型,product 不直接用)

class GuardManager {
public:
    GuardManager() = default;
    ~GuardManager() = default;
    GuardManager(const GuardManager&) = delete;
    GuardManager& operator=(const GuardManager&) = delete;

    static GuardManager& instance();

    struct Verdict {
        bool        should_abort = false;
        int         warn_count   = 0;
        GuardCategory last_category = GuardCategory::None;
    };

    Verdict check(const AgentContext& ctx, const GuardInput& in);
    void resetSession(const AgentContext& ctx);
};

}  // namespace agent::infra