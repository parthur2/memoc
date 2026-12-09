// builtin/web_search/web_text.h —— HTML 取文本（纯函数，可离线单测）
// 职责：实体反转义、去标签、按块抽取正文（fetch 模式与 html 引擎共用）。
#pragma once

#include <string>

namespace agent::infra::builtin::web {

/// HTML 实体反转义（& < > " &#39; &nbsp; 及数字实体）。
/// 参数：s = 原始文本。
std::string decodeEntities(const std::string& s);

/// 去标签并折叠空白（script/style 内容整段丢弃）。
/// 参数：html = HTML 片段。
std::string stripTags(const std::string& html);

/// 截断到 maxChars 个 UTF-8 字符（不切坏多字节序列，超出补省略号）。
/// 参数：s = 原文；maxChars = 字符上限（<=0 = 不限）。
std::string truncateChars(const std::string& s, int maxChars);

/// 一页网页的抽取结果。
struct PageText {
    std::string title;   // 页面标题（<title> 或 <h1>）
    std::string text;    // 正文纯文本
};

/// 从 HTML 里抽正文：去脚本/样式/注释，按块保留文本，超 maxChars 截断。
/// 参数：html = 页面 HTML；maxChars = 正文最大字符数（<=0 = 不限）。
PageText extractPageText(const std::string& html, int maxChars);

}  // namespace agent::infra::builtin::web
