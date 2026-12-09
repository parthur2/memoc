// http_stream.h —— 流式 HTTP 取数：边收边回调（下载落盘用），支持 Range / 中途中断
// 与 http_client 的整包 request() 同一套传输层（超时 / TLS / 重定向口径一致）。
#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace agent::http {

/// 流式请求的可调项。
struct StreamOptions {
    std::string method = "GET";
    std::vector<std::pair<std::string, std::string>> headers;  // 额外请求头（Range 等）
    std::string user_agent;
    std::string accept = "*/*";
    int timeout_sec = 60;              // 单次 recv 超时（秒）
    int max_redirects = 5;             // 最多跟随几跳 3xx
    bool verify_ssl = false;           // 是否校验服务端证书
    bool ignore_recv_timeout = false;  // 单次 recv 超时不算错（慢速下载用）
    bool head_only = false;            // 只要响应头就返回（探测用：不拉正文）
    /// 数据回调：收到一段就调一次（长度不定，落地方自己累加）。
    std::function<void(const char*, std::size_t)> on_data;
    /// 置 true 立即中止本次传输（暂停 / 取消）。
    const std::atomic<bool>* abort = nullptr;
};

/// 流式请求的结果（头信息 + 收了多少字节）。
struct StreamResponse {
    bool ok = false;
    int status = 0;
    std::string error;
    std::string error_kind;          ///< network/timeout/http/redirect/encoding/aborted
    std::string content_type;
    std::string final_url;
    std::string location;         ///< 3xx 的 Location（原始值）
    long long content_length = -1;   ///< Content-Length；-1 = 服务端没给
    bool accepts_ranges = false;     ///< Accept-Ranges: bytes
    std::string content_range;       ///< 原始头值（"bytes 0-0/12345"）
    std::string etag;
    std::string last_modified;
    long long bytes_received = 0;
    bool truncated = false;          ///< 中途断开（字节数少于 Content-Length）
    bool aborted = false;            ///< 被 abort 主动掐断
};

/// 发一次流式请求；数据经 opt.on_data 逐段回调。
/// 参数：url = 目标地址；opt = 请求选项；返回头信息与实际收到的字节数。
StreamResponse streamRequest(const std::string& url, const StreamOptions& opt);

/// 解析 Content-Range（"bytes 100-199/1234"）；成功返回 true，total 为总长度（-1 = 未知）。
bool parseContentRange(const std::string& value, long long* start, long long* end, long long* total);

}  // namespace agent::http
