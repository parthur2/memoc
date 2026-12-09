// utils/support/base64.h —— base64 编解码（零外部依赖，供上传附件 / 握手等复用）。
#pragma once

#include <cstddef>
#include <string>

namespace memoc::util {

// 字节序列 → base64 文本（含 '=' 补位）。data 为空 ⇒ 空串。
std::string base64Encode(const unsigned char* data, std::size_t n);
std::string base64Encode(const std::string& raw);

// base64 文本 → 字节序列。字符集非法 ⇒ 返回 false（不静默吞字节）。
bool base64Decode(const std::string& text, std::string* out);

}  // namespace memoc::util
