// midware/text_truncate.h —— midware 层唯一的 UTF-8 安全截断内核
// 分工：本文件管「内容截到多少字符」，log_format.h 管「一次输出多少字节」。
#pragma once

#include <cstddef>
#include <string>

namespace midware {
namespace detail {

// 把 n 回退到一个合法 UTF-8 字符边界（不把多字节字符切两半）。
inline std::size_t utf8BoundaryFloor(const std::string& s, std::size_t n) {
    if (n >= s.size()) return s.size();
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return n;
}

// 「头部保留 + 省略标注」截断（UTF-8 边界安全）。
// s 超过 maxBytes 时保留头部并追加「…<已省略 N 字节>」（N 按真实切点算），hint 非空则附注。
inline std::string truncateUtf8(const std::string& s, std::size_t maxBytes,
                                const std::string& hint) {
    if (s.size() <= maxBytes) return s;
    const std::size_t cut = utf8BoundaryFloor(s, maxBytes);
    std::string out = s.substr(0, cut);
    out += "…<已省略 ";
    out += std::to_string(s.size() - cut);
    out += " 字节";
    if (!hint.empty()) {
        out += "（";
        out += hint;
        out += "）";
    }
    out += ">";
    return out;
}

// 同上，但尾部标记自定义（tool output 用 "..."，不用「已省略」措辞）：
//   s.size() <= maxBytes → s；否则 s.substr(0, utf8BoundaryFloor(s,maxBytes)) + tail
inline std::string truncateUtf8Tail(const std::string& s, std::size_t maxBytes,
                                    const std::string& tail) {
    if (s.size() <= maxBytes) return s;
    return s.substr(0, utf8BoundaryFloor(s, maxBytes)) + tail;
}

}  // namespace detail
}  // namespace midware
