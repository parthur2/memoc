// builtin/web_search/web_request.cpp —— mode=request：发自定义 HTTP 请求（REST / API）。
#include "infra/tool/builtin/web_search/web_request.h"

#include "infra/tool/builtin/web_search/web_guard.h"

#include "../../../../../utils/support/http_client.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace agent::infra::builtin::web {

namespace {

/// 允许的请求方法（CONNECT / TRACE 等一律拒绝）。
const char* const kAllowedMethods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"};

/// 请求体上限（字节）：防止模型一次塞进几十万字把上下文撑爆。
constexpr long long kMaxRequestBodyBytes = 256 * 1024;

/// 禁止自定义的请求头：这些头由 HTTP 客户端自己控制，模型能改就会引发请求走私 / 主机头伪造。
bool isForbiddenHeader(const std::string& name) {
    std::string n;
    for (char c : name) n += (char)std::tolower((unsigned char)c);
    return n == "host" || n == "content-length" || n == "transfer-encoding" ||
           n == "connection" || n == "upgrade";
}

/// 方法是否在白名单里（大小写不敏感）。
bool methodAllowed(const std::string& method) {
    for (const char* m : kAllowedMethods) {
        if (method == m) return true;
    }
    return false;
}

/// 请求头里是否已经有某个名字（大小写不敏感）。
bool hasHeader(const std::vector<std::pair<std::string, std::string>>& hs, const std::string& name) {
    for (const auto& kv : hs) {
        std::string n;
        for (char c : kv.first) n += (char)std::tolower((unsigned char)c);
        if (n == name) return true;
    }
    return false;
}

/// 渲染响应：状态码 + 类型 + 正文。
std::string renderRequest(const std::string& url, const std::string& method, int status,
                          const std::string& content_type, const std::string& body,
                          long long ms, size_t raw_bytes) {
    std::string out = "请求: " + method + " " + url + " | 状态: " + std::to_string(status) +
                      " | 用时: " + std::to_string(ms) + "ms | 响应 " +
                      std::to_string(raw_bytes) + " 字节";
    if (!content_type.empty()) out += " (" + content_type + ")";
    out += "\n";
    if (!body.empty()) out += body + "\n";
    return out;
}

/// 校验请求方法 / 请求体大小 / 危险请求头；method = 出参（归一后的大写方法）。
bool checkRequestArgs(const WebArgs& args, std::string* method, std::string* err) {
    *method = args.method.empty() ? "GET" : args.method;
    if (!methodAllowed(*method)) {
        *err = "[web_bad_method] 不支持的请求方法: " + *method +
               "（只允许 GET / POST / PUT / PATCH / DELETE / HEAD / OPTIONS）。";
        return false;
    }
    if ((long long)args.body.size() > kMaxRequestBodyBytes) {
        *err = "[web_body_too_large] 请求体过大（" + std::to_string(args.body.size()) +
               " 字节，上限 " + std::to_string(kMaxRequestBodyBytes) + " 字节）。";
        return false;
    }
    for (const auto& kv : args.headers) {
        if (isForbiddenHeader(kv.first)) {
            *err = "[web_forbidden_header] 请求头 " + kv.first + " 由客户端控制，不能自定义。";
            return false;
        }
    }
    return true;
}

/// 拼 HTTP 选项：方法 / 请求体 / 超时 + 自定义头 + Content-Type 猜测 + 重定向守卫。
agent::http::HttpOptions buildOptions(const WebConfig& cfg, const WebArgs& args,
                                      const std::string& method) {
    agent::http::HttpOptions opt;
    opt.method = method;
    opt.body = args.body;
    opt.timeout_sec = cfg.timeout_sec;
    opt.max_body_bytes = cfg.max_response_bytes;
    opt.max_redirects = 3;
    opt.verify_ssl = true;
    opt.accept = "*/*";
    for (const auto& kv : args.headers) opt.headers.push_back(kv);
    if (!args.body.empty() && !hasHeader(opt.headers, "content-type")) {
        const bool jsonish = args.body[0] == '{' || args.body[0] == '[';
        opt.headers.push_back({"Content-Type", jsonish ? "application/json" : "text/plain"});
    }
    opt.redirect_guard = [&cfg](const std::string& next, std::string* e) {
        return checkFetchUrl(next, cfg.fetch_allow_hosts, cfg.fetch_allow_private, e);
    };
    return opt;
}

/// HTTP 失败 → 错误 marker。
std::string markerOf(const agent::http::Response& resp) {
    if (resp.error_kind == "timeout") return "web_timeout";
    if (resp.error_kind == "too_large") return "web_response_too_large";
    if (resp.error_kind == "encoding") return "web_gzip_unsupported";
    if (resp.error_kind == "redirect") return "web_request_blocked";
    return "web_http_error";
}

}  // namespace

void doRequest(const WebConfig& cfg, const WebArgs& args, ToolResult* r) {
    std::string method;
    std::string err;
    if (!checkRequestArgs(args, &method, &err)) {
        r->ok = false;
        r->error = err;
        return;
    }
    // 🔴 与 fetch 走**同一套** SSRF 防护：域名白名单 + 私有地址拦截 + 逐跳重定向校验。
    if (!checkFetchUrl(args.query, cfg.fetch_allow_hosts, cfg.fetch_allow_private, &err)) {
        r->ok = false;
        r->error = "[web_request_blocked] " + err;
        return;
    }
    const agent::http::HttpOptions opt = buildOptions(cfg, args, method);
    const auto t0 = std::chrono::steady_clock::now();
    const agent::http::Response resp = agent::http::request(args.query, opt);
    r->duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - t0).count();
    if (!resp.ok) {
        r->ok = false;
        r->error = "[" + markerOf(resp) + "] " + resp.error;
        return;
    }
    r->ok = true;
    r->output = renderRequest(resp.final_url.empty() ? args.query : resp.final_url, method,
                              resp.status, resp.content_type, resp.body, r->duration_ms,
                              resp.body.size());
    r->meta.emplace_back("status", std::to_string(resp.status));
    r->meta.emplace_back("bytes", std::to_string(resp.body.size()));
    r->meta.emplace_back("method", method);
    if (!resp.content_type.empty()) r->meta.emplace_back("content_type", resp.content_type);
}

}  // namespace agent::infra::builtin::web
