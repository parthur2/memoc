// internal/internal_def.h —— 内部机制定义（独立于用户会话的 agent yaml）
#pragma once

#include <map>
#include <string>

namespace agent::internal {

// 一个内部机制的定义（来自 agent/*.yaml，如 compress.yaml）。
// 通用字段 + 机制自有参数（params 里按 key 取，未知键一律收进来，机制自己解释）。
// 🔴 这里**没有** enabled / max_output_tokens：开关与输出上限都不由机制文件决定
//    （开关走 base_config 的全局段；输出上限由服务商默认，机制不设约束）。
struct InternalDef {
    std::string name;                    // 机制名（= yaml 文件名）
    std::string system;                  // system 消息模板（可空；含 {var} 占位）
    std::string prompt;                  // user 消息模板（必填；含 {var} 占位）
    double      temperature = 0.2;       // temperature：内部调用固定低温，避免摘要跑偏
    std::map<std::string, std::string> params;  // 其余标量参数（summary_marker 等）
};

}  // namespace agent::internal
