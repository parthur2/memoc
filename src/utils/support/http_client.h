// http_client.h —— 极简 HTTP/1.1 请求（本地 http 用，跨平台）
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace agent::http {

/// 一次请求的可调项（默认行为与旧的 postJson/getJson 一致）。
struct HttpOptions {
    std::string method = "GET";
    std::string body;                                      // POST 请求体
    std::string user_agent;                                  // 非空则作为 User-Agent 头
    std::string accept = "application/json, text/plain, */*";// Accept 头
    std::vector<std::pair<std::string, std::string>> headers;// 额外请求头（同名覆盖默认头）
    std::string api_key;                                    // 非空则附加 Authorization: Bearer
    int timeout_sec = 30;                                   // 单次收发超时（秒）
    long long max_body_bytes = 0;                           // 响应体上限（字节）；0 = 不限
    int max_redirects = 0;                                  // 最多跟随几跳 3xx；0 = 不跟随
    bool verify_ssl = false;                                // 是否校验服务端证书（fetch 模式用）
    /// 逐跳校验重定向目标；返回 false 即中止跟随（err 写原因）。
    /// 参数：url = 将要跟随的新地址；err = 失败原因。返回 true = 允许跟随。
    std::function<bool(const std::string& url, std::string* err)> redirect_guard;
};

struct Response {
    bool ok = false;        // 网络层是否成功（**响应被截断时也为 false**，见 truncated）
    int status = 0;         // HTTP 状态码（网络成功时有值）
    std::string body;       // 响应体
    std::string error;      // 网络/协议错误描述
    // 响应体在传输层被截断（chunked 分帧错位、长度行解析失败、超过 max_body_bytes 等）；
    // 此时 status 可能仍是 200，但 ok 为 false，body 只保留已收到的部分。
    bool truncated = false;
    int redirects = 0;      // 实际跟随的重定向跳数
    std::string content_type;  // 响应 Content-Type（含 charset）
    std::string final_url;     // 跟随重定向后的最终 URL
    std::string error_kind;    // 错误分类：network/timeout/http/too_large/encoding/redirect（成功时为空）
};

/// 向 url（形如 http://host:port/path）发送 application/json 的 POST。
/// apiKey 非空时附加 Authorization: Bearer <apiKey>。timeoutSec 为超时。
Response postJson(const std::string& url, const std::string& jsonBody,
                  const std::string& apiKey = {}, int timeoutSec = 60);

/// 向 url 发 HTTP/1.1 GET（无 body）；apiKey 非空时附加 Authorization: Bearer <apiKey>，
/// timeoutSec 为超时。返回口径与 postJson 一致（ok/status/body/error）。
Response getJson(const std::string& url, const std::string& apiKey = {}, int timeoutSec = 30);

/// 按 opt 发一次请求（自定义头 / 重定向 / 响应体上限 / 证书校验）。
/// 参数：url = 目标地址；opt = 请求选项；返回含状态码、最终 URL 与内容类型的响应。
Response request(const std::string& url, const HttpOptions& opt);

/// 流式 POST（SSE）：把响应正文按完整文本行回调，用于 OpenAI 兼容服务的 stream=true；
/// 返回 Response（ok/status/error），body 为累积的完整响应正文。
struct StreamCallbacks {
    std::string api_key;                       // 非空时附加 Bearer
    int timeout_sec = 60;                      // 单次 recv 超时
    // 🔴 本次请求的**总时长**上限（毫秒）。<=0 = 不限。
    //    与 timeout_sec 是两回事：timeout_sec 只在「一段时间没收到任何数据」时触发，
    //    模型持续吐数据时永远不超时（2026-10-26 现场：单轮空转 29 分钟不报错）。
    //    超限 ⇒ 停止读流并置 error（调用方看到失败，而不是无限等下去）。
    long long total_timeout_ms = 0;
    std::function<void(const std::string& line)> on_line;   // 每个完整行（如 "data: {...}"）
    bool* abort = nullptr;                     // 非空时，on_line 回调置 *abort=true 可提前中断流（不再继续 recv）
    // 取消判定（每次轮询都问一次）：返回 true = 该中断流了。
    // 🔴 为什么必须有它：只有 abort 指针的话，取消要等**收到下一行数据**才生效
    //    （模型思考时可能几十秒不出 token）⇒ 点了取消半天没反应。
    //    有了它，读流侧每 200ms 问一次 ⇒ 中断延迟 ≤ 200ms。
    std::function<bool()> cancelled;
    // 非空时：本次流是**被 abort 掐断**的（不是网络失败）⇒ 出参置 true。
    // 🔴 上层据此判「用户取消了」而不是「调用失败」⇒ 收口 reason=cancelled，不是 failed。
    bool* aborted = nullptr;
};
Response postJsonStream(const std::string& url, const std::string& jsonBody,
                        const StreamCallbacks& cb);

} // namespace agent::http
