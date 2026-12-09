// tool/toolsmanager/tool_desc_policy.h —— 工具说明（description）强制策略（纯函数层）
// 模型靠 description 判断「这个命令干什么」；没有说明 = 黑盒。本文件只做判定与处理，
// 策略来源由上层（midware）传入 ⇒ infra 不依赖 midware。
#pragma once

#include "infra/entity/tool_def.h"

#include <string>
#include <vector>

namespace agent::infra {

// 说明不合规时的处理方式。
enum class ToolDescAction {
    Skip = 0,   // 该工具不装配（模型看不到它）
    Error = 1,  // 装配期报错（has_error=true，由上层决定怎么中止）
    Warn = 2,   // 只告警，仍装配（说明补成「<工具名>（未提供说明）」）
};

struct ToolDescPolicy {
    bool required = true;                     // 是否强制工具必须有说明
    int min_len = 4;                         // 说明的最少字符数（要说明「这个命令目的是要做什么」）
    ToolDescAction action = ToolDescAction::Skip;
};

struct ToolDescViolation {
    std::string name;                         // 违规工具名
    std::string reason;                       // 违规原因（人类可读）
};

struct ToolDescResult {
    std::vector<ToolDef> tools;               // 处理后的工具清单
    std::vector<ToolDescViolation> violations; // 全部违规项
    bool has_error = false;                   // action=Error 且确有违规 ⇒ true
};

// 按策略检查工具清单的说明。
// 判定：说明为空 ⇒ 违规；说明非空但字符数 < min_len ⇒ 违规。
// required=false ⇒ 整个检查关闭，工具原样返回（不记违规）。
ToolDescResult applyToolDescPolicy(const std::vector<ToolDef>& tools,
                                    const ToolDescPolicy& policy);

}  // namespace agent::infra
