// dl_probe.h —— 探测资源：总大小 / 是否支持 Range（决定能否分片并发 + 断点续传）
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "dl_types.h"

namespace agent::download::core {

/// 探测结果。
struct ProbeResult {
    bool ok = false;
    std::string error;
    long long total = -1;         ///< 总字节；-1 = 未知
    bool supports_range = false;  ///< 服务端支持 Range（可分片并发 + 续传）
    std::string final_url;         ///< 跟随跳转后的最终地址（可复用以省掉每片的跳转解析）
    std::string etag;
    std::string last_modified;
    std::string content_type;
};

/// 探测 url 的总大小与 Range 支持情况（只取响应头，不拉正文）。
/// 参数：url = 资源地址；cfg = 超时与证书校验口径；headers = 额外请求头；返回探测结果。
ProbeResult probeResource(const std::string& url, const TaskConfig& cfg,
                          const std::vector<std::pair<std::string, std::string>>& headers);

}  // namespace agent::download::core
