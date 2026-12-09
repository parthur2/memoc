// infra/llm/llm_error_classify.h —— 服务端错误的**语义分类**（该不该重试）。
#pragma once

#include <string>
#include <string_view>

namespace agent::infra {

// 🔴 **为什么需要这个文件**（2026-10-28 真 LLM 实测，MiMo）：
//   原来的判据是「服务端给了**结构化 error** ⇒ 明确拒绝 ⇒ 不重试」。
//   那个判据把**两类完全不同的错误**混为一谈：
//     ① 真·明确拒绝：上下文超限 / 鉴权失败 / 模型名不存在 / 参数不合法
//        ⇒ 重发同一个请求**必然同样失败** ⇒ 不该重试。
//     ② 网关**上游瞬时故障**：MiMo（网关 Server: MiFE）在上游模型服务真的挂掉时
//        返回 HTTP 200 + 流内 `{"error":{"message":"Upstream Response Error"}}`
//        ⇒ 实测**重发同一个请求就成功**（2026-10-28 连测 37/37 通过，
//           失败的那次只跑了 654ms 就是上游拒了）。
//   ② 被判成 ① ⇒ 子 Agent 直接失败、整轮任务崩掉，
//   而实际上重试一次就能过（实测：agent_resume 恢复那一步偶发失败，
//   恢复出的子 Agent 状态 = failed，文件没写出来）。
//
// 🔴 **判据原则**：宁可多试一次（多花几十秒），也不要因为一次瞬时抖动
//    把整个任务判死。明确拒绝的特征是「**换个参数/换个 key/换个模型**才会变」，
//    瞬时故障的特征是「**原样重发**就会变」。

// 🔴 **请求格式类错误**（2026-10-30 MiMo 真 LLM 取证后新增）：
//   服务端 400 时，原因常在**我们自己拼的请求体**（实测：服务端截断了原生 tool_calls
//   的 arguments，本地不校验就回喂）⇒ 原样重发没用，但「剥掉坏 tool_call 再重发」有效。
inline bool isRequestFormatErrorText(std::string_view lower_msg) {
    if (lower_msg.find("invalid request parameters") != std::string_view::npos) return true;
    if (lower_msg.find("duplicate tool_call id") != std::string_view::npos) return true;
    if (lower_msg.find("tool_call id not found") != std::string_view::npos) return true;
    if (lower_msg.find("tool result's tool id not found") != std::string_view::npos) return true;
    return false;
}

// 服务端错误文案里，命中这些 = **永久拒绝**（重发无用）。
// 🔴 全部小写匹配（调用方先做小写化）。
inline bool isPermanentServerErrorText(std::string_view lower_msg) {
    // 🔴 格式类**优先**于下面的永久判据：它虽然也是「重发无用」，
    //    但有专门的修复重试路径（剥掉坏 tool_call 再发）⇒ 不能在这里被判死。
    if (isRequestFormatErrorText(lower_msg)) return false;
    // 上下文 / 长度类：请求本身太长，改参数才有用。
    // llama.cpp
    if (lower_msg.find("context size") != std::string_view::npos) return true;
    if (lower_msg.find("context_length_exceeded") != std::string_view::npos) return true;
    if (lower_msg.find("maximum context") != std::string_view::npos) return true;
    if (lower_msg.find("too many tokens") != std::string_view::npos) return true;
    if (lower_msg.find("max_tokens") != std::string_view::npos) return true;
    if (lower_msg.find("prompt is too long") != std::string_view::npos) return true;
    if (lower_msg.find("input is too long") != std::string_view::npos) return true;
    // 鉴权类：key 不对 / 没权限 ⇒ 重发没用，要换 key。
    if (lower_msg.find("unauthorized") != std::string_view::npos) return true;
    if (lower_msg.find("invalid api key") != std::string_view::npos) return true;
    if (lower_msg.find("incorrect api key") != std::string_view::npos) return true;
    if (lower_msg.find("authentication") != std::string_view::npos) return true;
    if (lower_msg.find("permission denied") != std::string_view::npos) return true;
    if (lower_msg.find("forbidden") != std::string_view::npos) return true;
    // 模型 / 端点类：模型名不存在 ⇒ 重发没用。
    if (lower_msg.find("model_not_found") != std::string_view::npos) return true;
    if (lower_msg.find("model not found") != std::string_view::npos) return true;
    if (lower_msg.find("does not exist") != std::string_view::npos) return true;
    if (lower_msg.find("no such model") != std::string_view::npos) return true;
    // 参数不合法：请求体本身有问题 ⇒ 重发同一个请求没用。
    if (lower_msg.find("invalid_request_error") != std::string_view::npos) return true;
    if (lower_msg.find("invalid parameter") != std::string_view::npos) return true;
    if (lower_msg.find("invalid_request") != std::string_view::npos) return true;
    if (lower_msg.find("unsupported") != std::string_view::npos) return true;
    return false;
}

// 服务端错误文案里，命中这些 = **瞬时故障**（原样重发可能就好）。
inline bool isTransientServerErrorText(std::string_view lower_msg) {
    // 网关的上游透传错误（MiMo/MiFE 实测）：上游模型服务真的挂了一下。
    if (lower_msg.find("upstream") != std::string_view::npos) return true;
    if (lower_msg.find("bad gateway") != std::string_view::npos) return true;
    if (lower_msg.find("gateway timeout") != std::string_view::npos) return true;
    if (lower_msg.find("service unavailable") != std::string_view::npos) return true;
    if (lower_msg.find("internal server error") != std::string_view::npos) return true;
    if (lower_msg.find("overloaded") != std::string_view::npos) return true;
    if (lower_msg.find("rate limit") != std::string_view::npos) return true;
    if (lower_msg.find("too many requests") != std::string_view::npos) return true;
    if (lower_msg.find("temporarily") != std::string_view::npos) return true;
    if (lower_msg.find("try again") != std::string_view::npos) return true;
    return false;
}

inline std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return out;
}

// 🔴 **总判据**：这条服务端错误该不该**原样重发**？
//   返回 true = 瞬时 ⇒ 该重试；false = 永久拒绝 ⇒ 重发无用。
inline bool isTransientServerError(std::string_view server_msg) {
    const std::string m = toLowerAscii(server_msg);
    // 🔴 **永久判据优先**：像 "invalid api key ... upstream" 这种混合文案，
    //    永久语义优先（重发肯定没用，判成瞬时只会白等）。
    if (isPermanentServerErrorText(m)) return false;
    return isTransientServerErrorText(m);
}

// 🔴 **这条错误是不是「请求格式类」**（可修复：剥掉坏 tool_call 后重发有意义）。
// 参数：server_msg = 服务端错误原文。返回 true = 格式类。
inline bool isRequestFormatError(std::string_view server_msg) {
    return isRequestFormatErrorText(toLowerAscii(server_msg));
}

}  // namespace agent::infra
