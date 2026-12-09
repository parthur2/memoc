// utils/support/fail_cost.h —— 失败成本（结构化）的统一编解码：token / 耗时 / 轮次。
// 编码形态 = 首行人类可读文本 + 第二行 JSON；解码取不到 ⇒ 当「没有成本信息」（不编数）。
#pragma once

#include <string>

namespace memoc::util::failcost {

// 一次失败已经烧掉的成本。
struct Cost {
    long long usage_tokens = 0;   // 已消耗 token
    double   performtk = 0.0;     // 平均输出速度（token/秒）
    long long duration_ms = 0;    // 耗时（毫秒）
    long long rounds = 0;         // 跑过的轮数
    long long failed_rounds = 0;  // 其中失败的轮数
};

// 编码成「首行文本 + 第二行 JSON」；human 里的换行压成空格（保证首行就是人类可读文本）。
std::string encode(const std::string& human, const Cost& cost);

// 从 errormsg 里解出结构化成本；没有 ⇒ false（out 不变）。
bool decode(const std::string& errormsg, Cost* out);

// errormsg 里的人类可读文本（首行）；无 ⇒ 空串。
std::string humanText(const std::string& errormsg);

}  // namespace memoc::util::failcost
