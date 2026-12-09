// dl_probe.cpp —— 资源探测实现（Range 能力 + 总大小）
#include "dl_probe.h"

#include "support/http_stream.h"
#include "support/warn_log.h"

#include <string>
#include <utility>
#include <vector>

namespace agent::download::core {

namespace {

// 组装探测请求的选项：只要响应头，带 Range: bytes=0-0。
http::StreamOptions probeOptions(const TaskConfig& cfg,
                                 const std::vector<std::pair<std::string, std::string>>& headers) {
    http::StreamOptions opt;
    opt.method = "GET";
    opt.accept = "*/*";
    opt.user_agent = "memoc-download/1.0";
    opt.timeout_sec = cfg.probe_timeout_sec > 0 ? cfg.probe_timeout_sec : 15;
    opt.verify_ssl = cfg.verify_ssl;
    opt.head_only = true;
    opt.headers.emplace_back("Range", "bytes=0-0");
    for (const auto& kv : headers) opt.headers.emplace_back(kv.first, kv.second);
    return opt;
}

// 206 ⇒ 服务端认 Range：从 Content-Range 取总大小。
bool fromPartial(const http::StreamResponse& r, ProbeResult* out) {
    long long start = -1, end = -1, total = -1;
    if (!http::parseContentRange(r.content_range, &start, &end, &total)) return false;
    out->supports_range = true;
    out->total = total;
    return true;
}

}  // namespace

ProbeResult probeResource(const std::string& url, const TaskConfig& cfg,
                          const std::vector<std::pair<std::string, std::string>>& headers) {
    ProbeResult out;
    http::StreamOptions opt = probeOptions(cfg, headers);
    const http::StreamResponse r = http::streamRequest(url, opt);
    if (r.status == 416) {
        // Range 越界 ⇒ 资源为空文件。
        out.ok = true;
        out.total = 0;
        out.supports_range = true;
        return out;
    }
    if (!r.ok) {
        out.error = r.error.empty() ? ("HTTP " + std::to_string(r.status)) : r.error;
        memoc::util::logWarn("下载探测失败 url=" + url + " status=" + std::to_string(r.status) +
                             " location=" + r.location + " final=" + r.final_url +
                             " err=" + out.error);
        return out;
    }
    out.etag = r.etag;
    out.last_modified = r.last_modified;
    out.content_type = r.content_type;
    out.final_url = r.final_url;
    if (r.status == 206) {
        if (!fromPartial(r, &out)) {
            out.error = "服务端返回 206 但缺少可解析的 Content-Range";
            return out;
        }
    } else {
        out.supports_range = false;
        out.total = r.content_length;
    }
    out.ok = true;
    return out;
}

}  // namespace agent::download::core
