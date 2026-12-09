// prompt/history_budget.h —— 历史工具输出的**长度预算**与诊断行保留
#pragma once

#include <cstddef>
#include <string>

namespace agent {
namespace history {

// 留头 + 留尾、省略中段，并把中段里的关键诊断行接回省略标记之后；截断点退到 UTF-8 字符首字节。
// s 为原文；maxLen 为触发压缩的长度（不超则原样返回），headLen / tailLen 为头尾保留字节数（tailLen=0 不留尾）。
std::string boundedText(const std::string& s, std::size_t maxLen,
                        std::size_t headLen, std::size_t tailLen);

// 历史里的工具输出（stdout/stderr/error）：800 字符，头 550 + 尾 200。
std::string boundedOutput(const std::string& s);

// 历史里的工具参数：200 字符，只留头 160。
std::string boundedParam(const std::string& s);

} // namespace history
}  // namespace agent
