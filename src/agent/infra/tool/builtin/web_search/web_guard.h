// builtin/web_search/web_guard.h —— fetch 目标的 SSRF 防护（协议 / 内网地址 / 域名白名单）
#pragma once

#include <string>
#include <vector>

namespace agent::infra::builtin::web {

/// 判断主机名是否解析到内网/保留地址（DNS 解析后逐个 IP 判定）。
/// 参数：host = 主机名；reason = 命中原因（未命中时为空）。
bool hostResolvesToPrivate(const std::string& host, std::string* reason);

/// 校验目标 URL 是否允许抓取：只允许 http/https、不得指向内网、须在白名单内。
/// 参数：url = 目标 URL；allowHosts = 域名白名单（空 = 任意公网）；
///       allowPrivate = 是否放行内网地址（内网自建服务场景）；err = 拒绝原因。
bool checkFetchUrl(const std::string& url, const std::vector<std::string>& allowHosts,
                   bool allowPrivate, std::string* err);

}  // namespace agent::infra::builtin::web
