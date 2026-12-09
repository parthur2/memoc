// utils/support/ctx_limit.h —— 工具输出字节上限的统一口径：上下文 / 6 / 3 个 token × 真实字节/token。
// 公式：limit_bytes = context_window / 18 (token) × kBytesPerToken；128K ⇒ 40KB（下限），256K ⇒ 50,972 字节。
// 下限 40KB；整行补齐容差 = 上限的 20%（超容差退回字节硬截断，并返回真实截断位置）。
#pragma once

#include <cstddef>

namespace memoc::util {

// 真实「字节 / token」比（实测：MiniMax-M3.1 3.63、mimo-v2.6 3.22、中文文档 3.58、纯英文代码 3.33）。
inline constexpr double kBytesPerToken = 3.5;

// 上下文的分母：/ 6（给工具结果的预算）再 / 3（再打 1/3 折）。
inline constexpr long long kContextShareDen = 18;

// 上下文未知时按多少算（128K = 主流模型的常见下限）。
inline constexpr long long kFallbackContextWindow = 131072;

// 单次读取的下限：40KB（小于它的结果一次读完）。
inline constexpr long long kMinToolOutputBytes = 40 * 1024;

// 「补齐整行」允许超出上限的比例（20%）；超出更多 ⇒ 按字节硬截断。
inline constexpr double kLineSnapToleranceRatio = 0.2;

// 工具输出字节上限（读法 C：ctx/18 token × 3.5 字节/token，且不低于 40KB）。
// 参数：context_window = 模型上下文 token 数（0 = 未知）。
inline long long toolOutputLimitBytes(long long context_window) {
    const long long win = context_window > 0 ? context_window : kFallbackContextWindow;
    const long long bytes = (long long)((double)win * kBytesPerToken / (double)kContextShareDen);
    return bytes > kMinToolOutputBytes ? bytes : kMinToolOutputBytes;
}

// 整行补齐的容差字节数（上限的 20%）。
inline long long lineSnapToleranceBytes(long long limit) {
    const long long t = (long long)((double)limit * kLineSnapToleranceRatio);
    return t > 0 ? t : 1;
}

}  // namespace memoc::util
