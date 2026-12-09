// builtin/web_search/web_request.h —— mode=request：自定义 HTTP 请求（method / headers / body）。
#pragma once

#include <string>

#include "infra/entity/tool_result.h"
#include "infra/entity/web_config.h"
#include "infra/tool/builtin/web_search/web_exec.h"

namespace agent::infra::builtin::web {

/// 执行一次自定义 HTTP 请求；结果或错误写入 r（失败时 r.ok=false）。
/// 参数：cfg = 网络配置；args = 调用参数（query 为 URL）；r = 出参。
void doRequest(const WebConfig& cfg, const WebArgs& args, ToolResult* r);

}  // namespace agent::infra::builtin::web
