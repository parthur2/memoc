// llm_text_util.h —— midware 端 LLM 文本处理纯函数(无 CEF 依赖)
// trimWs / utf8Count / truncateUtf8(UTF-8 边界安全)：midware 内的 tool_log 截断、
// assistant_text 字符统计等场景直接 include 本头，不反向依赖 agent。
#pragma once
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>

namespace midware {

// 去掉首尾空白
inline std::string trimWs(const std::string& s) {
    auto isNotWs = [](unsigned char c) { return !std::isspace(c); };
    std::string r = s;
    r.erase(r.begin(), std::find_if(r.begin(), r.end(), isNotWs));
    r.erase(std::find_if(r.rbegin(), r.rend(), isNotWs).base(), r.end());
    return r;
}

// UTF-8 码点计数(只数非 continuation byte,即 0xxxxxxx / 11xxxxxx / 10xxxxxx 不算)
inline std::size_t utf8Count(const std::string& s) {
    std::size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

// 按 UTF-8 边界截断到 max_bytes(超长部分留 <truncated/> 标记)
inline std::string truncateUtf8(const std::string& s, std::size_t max_bytes,
                                const std::string& marker = "<truncated/>") {
    if (s.size() <= max_bytes) return s;
    // 找到不切断多字节序列的位置
    std::size_t end = max_bytes;
    if (end > 0) {
        // 向后退 1~3 字节直到不是 continuation byte(0x80-0xBF)
        for (int back = 0; back < 4 && end > 0; ++back) {
            unsigned char c = (unsigned char)s[end - 1];
            if ((c & 0xC0) != 0x80) break;
            --end;
        }
    }
    return s.substr(0, end) + marker;
}

}  // namespace midware