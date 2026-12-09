// builtin/web_search/web_exec.h —— 搜索与抓取的执行与渲染
// 职责：按引擎配置发请求、解析结果、渲染成给模型看的文本。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "infra/entity/tool_result.h"
#include "infra/entity/web_config.h"

namespace agent::infra::builtin::web {

/// 一次 web_search 调用的参数。
struct WebArgs {
    std::string query;      // search = 搜索词；fetch / request = URL
    std::string mode;       // search（默认）| fetch | request
    std::string engine;     // 引擎 id；空或 auto = 按 auto_routes 选路
    int count = 0;          // 返回条数（<=0 = 用配置默认值）
    int offset = 0;         // 翻页偏移
    std::string freshness;  // 时间范围：day|week|month|year
    std::string method = "GET";  // request 模式：HTTP 方法
    std::vector<std::pair<std::string, std::string>> headers;  // request 模式：自定义请求头
    std::string body;             // request 模式：请求体
};

/// 执行一次搜索；结果或错误写入 r（失败时 r.ok=false）。
/// 参数：cfg = 网络配置；args = 调用参数；r = 出参。
void doSearch(const WebConfig& cfg, const WebArgs& args, ToolResult* r);

/// 执行一次网页抓取；结果或错误写入 r（失败时 r.ok=false）。
/// 参数：cfg = 网络配置；args = 调用参数（query 为 URL）；r = 出参。
void doFetch(const WebConfig& cfg, const WebArgs& args, ToolResult* r);

}  // namespace agent::infra::builtin::web
