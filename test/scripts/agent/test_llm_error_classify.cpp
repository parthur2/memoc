// test_llm_error_classify.cpp —— 服务端错误的**语义分类**（该不该原样重试）。
// 覆盖:永久拒绝的特征文案 / 瞬时故障的特征文案 / 混合文案的优先级 / 前缀互不误判。
// 🔴 存在理由:旧判据把「网关上游瞬时故障」判成永久拒绝 ⇒ 一次抖动就让子 Agent 判失败。
#include "infra/entity/chunk.h"   // kLlmServerErrorPrefix / kLlmTransientPrefix
#include "infra/llm/llm_error_classify.h"
#include "infra/llm/llm_error_policy.h"   // shouldRetryLlm

#include <iostream>
#include <string>
#include <vector>

using namespace agent::infra;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "PASS " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "FAIL " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

// 这些是**永久拒绝**：原样重发必然同样失败。
const std::vector<std::string>& permanentCases() {
    static const std::vector<std::string> kCases = {
        "Context size has been exceeded.",
        "this model's maximum context length is 32768 tokens",
        "context_length_exceeded",
        "max_tokens is too large",
        "The prompt is too long",
        "input is too long",
        "Incorrect API key provided",
        "invalid api key",
        "Unauthorized",
        "authentication failed",
        "Permission denied",
        "model_not_found",
        "The model `foo` does not exist",
        "no such model",
        "invalid_request_error: bad parameter",
        "unsupported parameter",
    };
    return kCases;
}

// 这些是**瞬时故障**：原样重发就可能成功。
const std::vector<std::string>& transientCases() {
    static const std::vector<std::string> kCases = {
        // MiMo / MiFE 实测
        "Upstream Response Error",
        "upstream request failed",
        "Bad Gateway",
        "Gateway Timeout",
        "Service Unavailable",
        "Internal Server Error",
        "model is overloaded",
        "rate limit exceeded",
        "Too Many Requests",
        "temporarily unavailable, please try again later",
    };
    return kCases;
}

}  // namespace

int main() {
    // ---- ① 永久拒绝 → 不该重试 ----
    for (const auto& msg : permanentCases()) {
        check(!isTransientServerError(msg),
              "永久拒绝不重试: " + msg,
              "被判成了瞬时");
    }
    // ---- ② 瞬时故障 → 该重试 ----
    for (const auto& msg : transientCases()) {
        check(isTransientServerError(msg),
              "瞬时故障要重试: " + msg,
              "被判成了永久拒绝");
    }
    // ---- ③ 混合文案：永久语义优先（"invalid api key" + "upstream"）----
    check(!isTransientServerError("invalid api key rejected by upstream gateway"),
          "混合文案：永久语义优先");
    // ---- ④ 大小写不敏感 ----
    check(isTransientServerError("UPSTREAM RESPONSE ERROR"), "大写也算瞬时");
    check(!isTransientServerError("CONTEXT SIZE HAS BEEN EXCEEDED"), "大写也算永久");
    // ---- ⑤ 空文案 → 不重试（没有信息就别瞎试）----
    check(!isTransientServerError(""), "空文案不重试");
    // ---- ⑥ 前缀互不误判（否则上层会把瞬时错误当永久拒绝 break 掉）----
    check(std::string(kLlmServerErrorPrefix).rfind(kLlmTransientPrefix, 0) != 0,
          "kLlmTransientPrefix 不是 kLlmServerErrorPrefix 的前缀");
    check(std::string(kLlmTransientPrefix).rfind(kLlmServerErrorPrefix, 0) != 0,
          "kLlmServerErrorPrefix 不是 kLlmTransientPrefix 的前缀");
    check(std::string(kLlmServerErrorPrefix).rfind("LLM 服务端返回错误", 0) == 0,
          "kLlmServerErrorPrefix 文案未变（老逻辑靠它判不重试）");
    // ---- ⑦ 本地配置缺失（没有可用模型）⇒ 不重试 ----
    //    🔴 不挡的话会按 5s/10s/15s 退避连发 4 次（≈30s）+ 连接超时 ⇒「配置缺失」看起来像卡死。
    LlmRetryPolicy pol;
    pol.round_max_retries = 3;
    pol.msg_max_retries = 20;
    const std::string cfg_err = std::string(kLlmLocalConfigErrorPrefix) +
                                "[no_model] 没有可用的模型：registry 里没有默认模型。";
    check(!shouldRetryLlm(pol, cfg_err, 0), "本地配置缺失不重试（别把配置问题拖成几分钟）");
    check(!shouldRetryLlm(pol, cfg_err, 2), "本地配置缺失：第 2 次也不重试");
    check(shouldRetryLlm(pol, "无法连接 127.0.0.1:8091", 0), "网络类错误仍然重试");
    check(std::string(kLlmLocalConfigErrorPrefix).rfind("LLM 本地配置错误", 0) == 0,
          "kLlmLocalConfigErrorPrefix 文案未变（重试判据靠它）");

    std::cout << (g_fail == 0 ? "ALL PASS" : "HAS FAILURE")
              << "  pass=" << g_pass << " fail=" << g_fail << "\n";
    return g_fail == 0 ? 0 : 1;
}
