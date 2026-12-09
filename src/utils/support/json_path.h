// json_path.h —— 按路径从 JSON 里取值（工具入参的字段定位）
// 路径语法：field / a.b / a[0].b（[] 下标只认非负整数）。
#pragma once

#include <string>

#include "support/json_mini.h"

namespace memoc::util {

// 按路径取 JSON 里的值并转成字符串。
// 参数：root = 根对象；path = 路径（空串 ⇒ 恒返回空串）。
// 返回：命中且是字符串 ⇒ 原文；命中但不是字符串 ⇒ 该值的 JSON 文本；未命中 ⇒ 空串。
std::string jsonPathString(const json_mini::Value& root, const std::string& path);

// 按路径从 JSON **文本**取值（工具入参 ⇒ 卡头摘要/悬浮正文的取法）。
// 参数：text = JSON 原文；path = 路径（空串 ⇒ 恒返回空串）。
// 返回：同 jsonPathString；文本不是合法 JSON ⇒ 空串。
std::string jsonPathStringFromText(const std::string& text, const std::string& path);

}  // namespace memoc::util
