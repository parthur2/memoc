// builtin/web_search/web_url.h —— 请求 URL 组装（纯函数，可离线单测）
// 职责：把「引擎配置 + 查询词 + 条数/偏移/时间范围」拼成最终请求 URL。
#pragma once

#include <string>

#include "infra/entity/web_config.h"

namespace agent::infra::builtin::web {

/// 按引擎配置组装请求 URL（替换 {query}/{count}/{offset}，补 count/offset/freshness/extra 参数）。
/// 参数：cfg = 引擎配置；query = 查询词；count/offset = 条数与偏移；freshness = 时间范围（空 = 不传）。
std::string buildRequestUrl(const WebEngineConfig& cfg, const std::string& query,
                            int count, int offset, const std::string& freshness);

/// 按引擎配置组装 POST 请求体（替换 {query}/{count}/{offset}；空 body = 无体）。
/// 参数：cfg = 引擎配置；query = 查询词；count/offset = 条数与偏移。
std::string buildRequestBody(const WebEngineConfig& cfg, const std::string& query,
                             int count, int offset);

}  // namespace agent::infra::builtin::web
