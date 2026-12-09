// log_format.h —— midware 日志行的**有界**格式化内核
// vsprintf_s 放不下时不截断而是走 invalid-parameter handler，故有界格式化只此一份。
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <string>

namespace midware {
namespace detail {

// 把 (fmt, a) 格式化进「不超过 maxBytes 字节（含结尾 NUL）」的 std::string。
inline std::string formatBounded(const char* fmt, va_list a, std::size_t maxBytes) {
    if (maxBytes == 0) return std::string();

    std::string buf(maxBytes, '\0');
    va_list ac;
    va_copy(ac, a);
    const int need = std::vsnprintf(&buf[0], buf.size(), fmt, ac);
    va_end(ac);

    if (need < 0) {
        buf.resize(maxBytes - 1);
        buf += "…<截断>";
        return buf;
    }

    const std::size_t n = static_cast<std::size_t>(need);
    if (n < buf.size()) {
        buf.resize(n);
        return buf;
    }
    buf.resize(maxBytes - 1);
    buf += "…<截断 " + std::to_string(n - (maxBytes - 1)) + " 字节>";
    return buf;
}

}  // namespace detail
}  // namespace midware
