// http_stream.cpp —— 流式 HTTP 取数实现（下载落盘的传输底座）
#include "support/http_stream.h"
#include "support/http_transport.h"

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace agent::http {

namespace {

using detail::ResponseHead;
using detail::Transport;
using detail::WsaGuard;

// 请求头里是否已有这个字段（不区分大小写）。
bool hasHeader(const std::vector<std::pair<std::string, std::string>>& headers, const std::string& name) {
    for (const auto& kv : headers) {
        if (kv.first.size() != name.size()) continue;
        bool same = true;
        for (size_t i = 0; i < name.size(); ++i) {
            const char a = (char)std::tolower((unsigned char)kv.first[i]);
            const char b = (char)std::tolower((unsigned char)name[i]);
            if (a != b) { same = false; break; }
        }
        if (same) return true;
    }
    return false;
}

// 收满响应头（到 \r\n\r\n）；pending 保留头之后的正文字节（不能丢）。
bool readHead(Transport& t, ResponseHead* head, std::string* pending, std::string* err) {
    char buf[8192];
    for (;;) {
        int n = t.recv(buf, sizeof(buf));
        if (n <= 0) {
            *err = detail::isTimeoutCode(t.lastError()) ? "请求超时（等待响应头超时）" : "无响应 / 连接被关闭";
            return false;
        }
        pending->append(buf, (size_t)n);
        bool tooBig = false;
        if (detail::takeResponseHead(*pending, head, &tooBig)) return true;
        if (tooBig) { *err = "响应头超过 64KB 上限"; return false; }
    }
}

// 把已收到的字节喂给调用方；返回 false = 被 abort 掐断。
bool feedBody(Transport& t, std::string* pending, bool chunked, long long* chunkRemain,
              bool* doneReading, const StreamOptions& opt, long long* received) {
    auto feed = [&](const char* d, std::size_t n) {
        if (opt.on_data && n) opt.on_data(d, n);
        *received += (long long)n;
    };
    if (!chunked && !pending->empty()) {
        feed(pending->data(), pending->size());
        pending->clear();
    }
    char buf[16384];
    for (;;) {
        const int n = t.recv(buf, sizeof(buf));
        if (n <= 0) break;
        pending->append(buf, (size_t)n);
        bool abortNow = opt.abort && opt.abort->load();
        if (chunked) {
            if (!detail::pumpChunked(*pending, *chunkRemain, *doneReading, feed, &abortNow)) return false;
            if (*doneReading) break;
        } else {
            feed(pending->data(), pending->size());
            pending->clear();
        }
        if (abortNow) { *doneReading = true; break; }
    }
    return true;
}

// 头信息 → StreamResponse。
void fillHead(const ResponseHead& head, StreamResponse& r) {
    r.status = head.status;
    r.content_type = head.content_type;
    r.content_range = head.content_range;
    r.etag = head.etag;
    r.last_modified = head.last_modified;
    r.location = head.location;
    r.accepts_ranges = head.accept_ranges.find("bytes") != std::string::npos;
    if (!head.content_length.empty()) {
        r.content_length = std::atoll(head.content_length.c_str());
    }
}

// 收流失败时按「收到多少 / 应收多少」判定是不是被截断。
void markTruncated(StreamResponse& r) {
    if (r.content_length >= 0 && r.bytes_received < r.content_length) {
        r.truncated = true;
    }
}

// 收正文：正常结束 / chunked 错位 / 被 abort 掐断，三种收口都在这里。
StreamResponse readBody(Transport& t, std::string& pending, const ResponseHead& head,
                        const StreamOptions& opt, StreamResponse r) {
    bool doneReading = false;
    long long chunkRemain = -1;
    const bool intact = feedBody(t, &pending, head.chunked, &chunkRemain, &doneReading, opt,
                                 &r.bytes_received);
    if (!intact) {
        r.error = "chunked 响应流解析失败（响应被截断）";
        r.error_kind = "network";
        markTruncated(r);
        return r;
    }
    if (opt.abort && opt.abort->load()) {
        r.aborted = true;
        r.error = "已中断";
        r.error_kind = "aborted";
        markTruncated(r);
        return r;
    }
    markTruncated(r);
    if (r.truncated) {
        r.error = "连接提前关闭（已收到 " + std::to_string(r.bytes_received) + " 字节）";
        r.error_kind = "network";
    }
    return r;
}

// 单跳请求（不含重定向）：连接 → 读头 → 收正文。
StreamResponse fetchOnce(const std::string& url, const StreamOptions& opt) {
    StreamResponse r;
    std::string scheme, host, port, path;
    if (!detail::parseUrl(url, scheme, host, port, path)) {
        r.error = "不支持的 URL（仅支持 http/https）：" + url;
        r.error_kind = "network";
        return r;
    }
    std::vector<std::pair<std::string, std::string>> extra;
    if (!opt.user_agent.empty()) extra.emplace_back("User-Agent", opt.user_agent);
    // 🔴 显式 Accept 优先：调用方在 headers 里给了 Accept（如 GitHub 资产端点要
    //    application/octet-stream），若还把默认的 */* 排在前面，服务端可能按 */* 返回元数据。
    if (!opt.accept.empty() && !hasHeader(opt.headers, "Accept")) extra.emplace_back("Accept", opt.accept);
    for (const auto& kv : opt.headers) extra.emplace_back(kv.first, kv.second);

    WsaGuard wsa;
    Transport t;
    std::string err;
    if (!detail::connectAndSend(opt.method, scheme, host, port, path, {}, extra,
                                opt.timeout_sec, opt.verify_ssl, t, err)) {
        r.error = err;
        r.error_kind = err.find("超时") != std::string::npos ? "timeout" : "network";
        return r;
    }
    ResponseHead head;
    std::string pending;
    if (!readHead(t, &head, &pending, &err)) {
        r.error = err;
        r.error_kind = err.find("超时") != std::string::npos ? "timeout" : "network";
        return r;
    }
    r.final_url = url;
    fillHead(head, r);
    if (!head.content_encoding.empty() && head.content_encoding != "identity") {
        r.error = "响应使用内容编码 " + head.content_encoding + "（当前不支持解码）";
        r.error_kind = "encoding";
        return r;
    }
    if (detail::isRedirectStatus(head.status)) return r;
    r.ok = (r.status >= 200 && r.status < 300);
    if (!r.ok) {
        r.error = "HTTP " + std::to_string(r.status);
        r.error_kind = "http";
        return r;
    }
    if (opt.head_only) return r;
    return readBody(t, pending, head, opt, r);
}

}  // namespace

bool parseContentRange(const std::string& value, long long* start, long long* end, long long* total) {
    if (start) *start = -1;
    if (end) *end = -1;
    if (total) *total = -1;
    const std::string tag = "bytes ";
    if (value.rfind(tag, 0) != 0) return false;
    std::string rest = value.substr(tag.size());
    const size_t slash = rest.find('/');
    if (slash == std::string::npos) return false;
    const std::string range = rest.substr(0, slash);
    const std::string totalText = rest.substr(slash + 1);
    const size_t dash = range.find('-');
    if (dash == std::string::npos) return false;
    if (start) *start = std::atoll(range.substr(0, dash).c_str());
    if (end) *end = std::atoll(range.substr(dash + 1).c_str());
    if (total && totalText != "*") *total = std::atoll(totalText.c_str());
    return true;
}

StreamResponse streamRequest(const std::string& url, const StreamOptions& opt) {
    StreamResponse r;
    std::string cur = url;
    for (int hop = 0; hop <= opt.max_redirects; ++hop) {
        r = fetchOnce(cur, opt);
        const bool redirect = detail::isRedirectStatus(r.status) && !r.location.empty();
        if (redirect && hop < opt.max_redirects) {
            cur = detail::resolveLocation(cur, r.location);
            continue;
        }
        if (redirect) {
            r.error = "重定向次数超过上限 " + std::to_string(opt.max_redirects);
            r.error_kind = "redirect";
        }
        return r;
    }
    r.error = "重定向次数超过上限 " + std::to_string(opt.max_redirects);
    r.error_kind = "redirect";
    return r;
}

}  // namespace agent::http
