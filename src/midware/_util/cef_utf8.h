// cef_utf8.h —— midware 端 CefString → UTF-8 统一封装。
// 避免 Windows locale 下 CEF 默认 ANSI 转码导致 CJK 乱码。
// 用法: 把 args->GetString(N).ToString() 改为 midware::cefToUtf8(args->GetString(N))。
#pragma once
// cef_string.h 在 CEF 的 include/internal/ 子目录下(非公开 API,但本仓库是 CEF 内嵌消费者)。
// memc target_include_directories 已把 ${CEF_DIR} 与 ${CEF_DIR}/include 加进搜索路径,
// 因此 "include/internal/cef_string.h" 可解析为 ${CEF_DIR}/include/internal/cef_string.h。
#include "include/internal/cef_string.h"
#include <string>

namespace midware {

inline std::string cefToUtf8(const CefString& cs) {
// CefString → std::string(UTF-8)。
// Windows: CEF 内部已是 UTF-16,默认 ToString() 在某些 locale 下会做 ANSI 转码 → CJK 乱码。
//   显式走 cef_string_to_utf8,确保 UTF-8 输出。
// Linux/macOS: CefString 内部已是 UTF-8,ToString() 直接拿。
#ifdef _WIN32
    if (cs.empty()) return {};
    cef_string_utf8_t utf8 = {};
    if (cef_string_to_utf8(cs.c_str(), cs.length(), &utf8)) {
        std::string out(reinterpret_cast<const char*>(utf8.str), utf8.length);
        cef_string_utf8_clear(&utf8);
        return out;
    }
    // 显式转换失败时回落 ToString()(极端情况,不应常态出现)
    return cs.ToString();
#else
    return cs.ToString();
#endif
}

}  // namespace midware