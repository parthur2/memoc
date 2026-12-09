// builtin/web_search/web_parse.h —— 三种引擎解析器（rss / json / html，纯函数）
// 职责：把各后端的原始响应归一化成统一的 WebResult 列表。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "infra/entity/web_config.h"

namespace agent::infra::builtin::web {

/// 一条搜索结果（各引擎归一化后的统一形态）。
struct WebResult {
    std::string title;
    std::string url;
    std::string snippet;
    std::vector<std::pair<std::string, std::string>> extras;  // 附加字段（显示名 → 值）
};

/// rss 型解析：<item> 里取 title / link / description。
/// 参数：body = RSS 文本。
std::vector<WebResult> parseRss(const std::string& body);

/// json 型解析：按 results_path 找数组，再按字段名取值（字段名支持点路径）。
/// 参数：cfg = 引擎配置；body = JSON 文本。
std::vector<WebResult> parseJson(const WebEngineConfig& cfg, const std::string& body);

/// html 型解析：按 item_pattern 正则切块，取捕获组里的标题/链接/摘要。
/// 参数：cfg = 引擎配置；body = HTML 文本。
std::vector<WebResult> parseHtml(const WebEngineConfig& cfg, const std::string& body);

/// 按引擎类型分派解析。
/// 参数：cfg = 引擎配置；body = 原始响应体。
std::vector<WebResult> parseByType(const WebEngineConfig& cfg, const std::string& body);

}  // namespace agent::infra::builtin::web
