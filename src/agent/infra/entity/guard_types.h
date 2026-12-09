// infra/entity/guard_types.h —— 守卫检测的输入/类别(纯数据类型)
// 从 infra/guard/guard_manager.h 提取,放 entity 层让 product 可直接 include 而不必带 manager。
// 历史: 原 guard_manager.h 第 11-25 行的 enum GuardCategory + struct GuardInput + Verdict。
#pragma once

#include <cstddef>
#include <string>

namespace agent::infra {

enum class GuardCategory {
    TextLoop,
    ToolLoop,
    None,
};

struct GuardInput {
    GuardCategory category = GuardCategory::None;
    std::string   text;
    std::string   tool_name;
    std::string   tool_args_json;
    bool          tool_ok = true;
    int           round_no = 0;
};

// guard 循环检测阈值（真源 = registry 的 agent.guard.*；装配期灌进 AgentContext）。
// 🔴 检测器（AgentGuard）只认这份结构 ⇒ 阈值改这里就够，不改检测逻辑。
struct GuardSettings {
    bool        enabled = true;                      // 总开关
    int         max_number_of_cycles = 6;            // 同一段文字出现次数阈值
    int         tool_cycle_max = 5;                  // 连续相同工具(同参数)次数阈值
    int         tool_group_cycle_max = 5;            // 3 工具组循环阈值
    int         tool_max_consecutive_errors = 5;     // 工具连续失败次数阈值
    int         warn_threshold = 5;                  // 警告次数达此值 ⇒ 中断本轮任务
    std::size_t min_section_chars = 30;              // 参与判段的最小字符数
    std::size_t min_text_chars = 10 * 1024;          // 文本总量 < 此值不参与循环判断
    // 本轮文本的**行重复率**上限（百分比，0~100）。超过 ⇒ 判「模型空转」。
    // 🔴 0 = 关闭该检测。现场依据：2026-10-26 round 263 思考 245939 字符 / 3011 行 /
    //    唯一行仅 46 行 ⇒ 重复率 98.5%（正文与工具调用都正常，光看它们查不出来）。
    int           repeat_ratio = 60;
};

}  // namespace agent::infra