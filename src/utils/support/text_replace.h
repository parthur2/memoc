// utils/support/text_replace.h —— 文本替换内核：统计出现次数 + 全部替换（供文件工具与测试共用）。
#pragma once

#include <cstddef>
#include <string>

namespace memoc::util {

// 统计 needle 在 hay 里**不重叠**的出现次数。
// 参数：hay = 被检索文本；needle = 检索串。返回：出现次数（needle 为空 ⇒ 0）。
inline std::size_t countOccurrences(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return 0;
    std::size_t count = 0;
    std::size_t pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

// 把 hay 里 needle 的所有出现替换成 to，命中数写进 *matches。
// 参数：hay = 被改文本（就地改写）；needle = 被替换串；to = 替换串（允许为空）；matches = 命中次数（可为 nullptr）。
// 返回：true = 至少命中一次。🔴 先收集命中位置再一次性拼新串 ⇒ to 为空串也不会死循环。
inline bool replaceAllOccurrences(std::string* hay, const std::string& needle,
                                  const std::string& to, std::size_t* matches) {
    if (!hay || needle.empty()) {
        if (matches) *matches = 0;
        return false;
    }
    std::string out;
    std::size_t pos = 0;
    std::size_t count = 0;
    while (true) {
        const std::size_t hit = hay->find(needle, pos);
        if (hit == std::string::npos) break;
        out.append(*hay, pos, hit - pos);
        out.append(to);
        pos = hit + needle.size();
        ++count;
    }
    if (count == 0) {
        if (matches) *matches = 0;
        return false;
    }
    out.append(*hay, pos, std::string::npos);
    hay->swap(out);
    if (matches) *matches = count;
    return true;
}

}  // namespace memoc::util
