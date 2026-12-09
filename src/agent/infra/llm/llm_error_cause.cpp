// infra/llm/llm_error_cause.cpp —— 错误文本 → 原因分类（超时 / 4xx / 5xx / 网络 / 配置 / 错误）。
#include "infra/llm/llm_error_cause.h"

#include "infra/llm/llm_error_classify.h"

#include <cctype>
#include <string>
#include <string_view>

namespace agent::infra {

namespace {

// 错误文本转小写（ASCII）。
std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return out;
}

// 小写文本里是否含子串。
bool has(const std::string& lower, const char* needle) {
    return lower.find(needle) != std::string::npos;
}

// 从 "HTTP 503: ..." 抠出状态码（抠不到返回 0）。
int httpStatusOf(const std::string& lower) {
    const size_t p = lower.find("http ");
    if (p == std::string::npos) return 0;
    size_t i = p + 5;
    if (i >= lower.size() || !std::isdigit((unsigned char)lower[i])) return 0;
    int code = 0;
    int digits = 0;
    while (i < lower.size() && std::isdigit((unsigned char)lower[i]) && digits < 3) {
        code = code * 10 + (lower[i] - '0');
        ++i;
        ++digits;
    }
    return digits == 3 ? code : 0;
}

// 超时类关键词。
bool isTimeoutText(const std::string& lower) {
    return has(lower, "超时") || has(lower, "timeout") || has(lower, "timed out") ||
           has(lower, "etimedout");
}

// 网络类关键词（连接被关闭 / 无响应 / DNS 失败等）。
bool isNetworkText(const std::string& lower) {
    return has(lower, "无响应") || has(lower, "连接被关闭") || has(lower, "reset by peer") ||
           has(lower, "无法连接") || has(lower, "getaddrinfo") || has(lower, "socket");
}

// 配置类关键词（模型没配 / URL 非法 / 内容编码不支持）。
bool isConfigText(const std::string& lower) {
    return has(lower, "本地配置错误") || has(lower, "没有可用的模型") ||
           has(lower, "不支持的 url") || has(lower, "内容编码");
}

// 流内错误（HTTP 200 + SSE 错误段）没有状态码 ⇒ 靠**服务端语义**判 4xx/5xx。
// 参数：lower = 小写化后的错误文本。返回：原因分类标签。
std::string classifyServerText(const std::string& lower) {
    // 永久拒绝（鉴权/模型/参数/上下文超限）⇒ 与 4xx 同类。
    if (isPermanentServerErrorText(lower)) return "4xx";
    // 瞬时故障（上游挂/网关/过载/限流）⇒ 与 5xx 同类。
    if (isTransientServerErrorText(lower)) return "5xx";
    return "错误";
}

}  // namespace

// 按错误文本判定原因分类。
// 参数：err_text = 错误原文。返回：分类标签（判不出 ⇒ "错误"）。
std::string classifyErrorCause(std::string_view err_text) {
    const std::string lower = lowerAscii(err_text);
    // 🔴 **HTTP 状态码优先**：文案带状态码时按码定类
    //    （"HTTP 504: gateway timeout" 含「timeout」但它是 5xx，不是超时）。
    const int code = httpStatusOf(lower);
    if (code >= 400 && code < 500) return "4xx";
    if (code >= 500 && code < 600) return "5xx";
    if (isTimeoutText(lower)) return "超时";
    if (isConfigText(lower)) return "配置";
    if (isNetworkText(lower)) return "网络";
    return classifyServerText(lower);
}

}  // namespace agent::infra
