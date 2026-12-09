// http_client.cpp —— 极简 HTTP/1.1 请求（跨平台实现）
// 两条通道：旧通道（postJson/getJson/postJsonStream，行为不变）+ 新通道（request，选项化）。
#include "support/http_client.h"
#include "support/http_transport.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace agent::http {

namespace {

using detail::ResponseHead;
using detail::Transport;
using detail::WsaGuard;

// 收满整个响应（对端关闭 / 出错 / 超时为止）→ 切出状态行与正文 → 填 Response。
// postJson 与 getJson 的收包口径**必须同一份**：`ok` 只看 2xx，`error` 在 0 状态、
// 空 body、有 body 三种情况下文本不同（调用方就是把 error 直接弹给用户看的）。
void readAllAndFill(Transport& t, Response& r) {
    std::string raw;
    char buf[8192];
    for (;;) {
        int n = t.recv(buf, sizeof(buf));
        if (n > 0) raw.append(buf, (size_t)n);
        else break;
    }

    auto sep = raw.find("\r\n\r\n");
    std::string head = raw.substr(0, sep);
    std::string body = sep == std::string::npos ? "" : raw.substr(sep + 4);
    r.status = detail::parseStatus(head);
    r.body = body;
    r.ok = (r.status >= 200 && r.status < 300);
    if (!r.ok) {
        if (r.status == 0) r.error = "无响应 / 连接被关闭";
        else if (body.empty()) r.error = "HTTP " + std::to_string(r.status);
        else r.error = "HTTP " + std::to_string(r.status) + ": " + body.substr(0, 300);
    }
}

// chunked 响应体：把解出的块数据写进 body（超上限则截断并置 tooLarge）。
bool pumpChunkedBody(std::string& pending, long long& chunkRemain, bool& done,
                     long long maxBody, std::string* body, bool* tooLarge, std::string* err) {
    const bool ok = detail::pumpChunked(pending, chunkRemain, done,
                                        [&](const char* d, std::size_t len) {
                                            long long room = maxBody > 0 ? maxBody - (long long)body->size() : (long long)len;
                                            if (room < 0) room = 0;
                                            if (maxBody > 0 && (long long)len > room) {
                                                body->append(d, (size_t)room);
                                                *tooLarge = true;
                                            } else {
                                                body->append(d, len);
                                            }
                                        }, nullptr);
    if (!ok) { *err = "chunked 响应流解析失败（响应被截断）"; return false; }
    return true;
}

// 读取完整响应：拆头 + 体；体超过 maxBody 时截断并置 tooLarge。
bool readFullResponse(Transport& t, long long maxBody, ResponseHead* head,
                      std::string* body, bool* tooLarge, std::string* err) {
    std::string pending;
    bool headDone = false, done = false;
    long long chunkRemain = -1;
    char buf[8192];
    while (!done) {
        int n = t.recv(buf, sizeof(buf));
        if (n <= 0) {
            if (headDone && body->empty() && detail::isTimeoutCode(t.lastError())) {
                *err = "请求超时（等待响应超时）";
            }
            break;
        }
        pending.append(buf, (size_t)n);
        if (!headDone) {
            bool tooBig = false;
            if (!detail::takeResponseHead(pending, head, &tooBig)) {
                if (tooBig) { *err = "响应头超过 64KB 上限"; return false; }
                continue;
            }
            headDone = true;
            if (head->chunked) continue;
        }
        if (!head->chunked) {
            long long room = maxBody > 0 ? maxBody - (long long)body->size() : (long long)pending.size();
            if (room < 0) room = 0;
            if (maxBody > 0 && (long long)pending.size() > room) {
                body->append(pending.data(), (size_t)room);
                pending.clear();
                *tooLarge = true;
                return true;
            }
            body->append(pending);
            pending.clear();
            continue;
        }
        if (!pumpChunkedBody(pending, chunkRemain, done, maxBody, body, tooLarge, err)) {
            return false;
        }
        if (*tooLarge) return true;
    }
    if (!headDone) { *err = "无响应 / 连接被关闭"; return false; }
    return true;
}

// 旧通道的请求头：Accept: application/json + 可选 Bearer 鉴权。
std::vector<std::pair<std::string, std::string>> legacyHeaders(const std::string& apiKey) {
    std::vector<std::pair<std::string, std::string>> extra;
    extra.emplace_back("Accept", "application/json");
    if (!apiKey.empty()) extra.emplace_back("Authorization", "Bearer " + apiKey);
    return extra;
}

// 按状态/正文填 Response.error（口径与旧通道一致）。
void fillError(Response& r) {
    if (r.status == 0) { r.error = "无响应 / 连接被关闭"; return; }
    if (r.body.empty()) { r.error = "HTTP " + std::to_string(r.status); return; }
    r.error = "HTTP " + std::to_string(r.status) + ": " + r.body.substr(0, 300);
}

// 发一次请求并读回响应；成功返回 true，失败时 err 已填。
bool fetchOnce(const std::string& url, const HttpOptions& opt, ResponseHead* head,
               std::string* body, bool* tooLarge, std::string* err) {
    std::string scheme, host, port, path;
    if (!detail::parseUrl(url, scheme, host, port, path)) {
        *err = "不支持的 URL（仅支持 http/https）：" + url;
        return false;
    }
    std::vector<std::pair<std::string, std::string>> extra;
    if (!opt.user_agent.empty()) extra.emplace_back("User-Agent", opt.user_agent);
    if (!opt.accept.empty()) extra.emplace_back("Accept", opt.accept);
    if (!opt.api_key.empty()) extra.emplace_back("Authorization", "Bearer " + opt.api_key);
    for (const auto& kv : opt.headers) extra.emplace_back(kv.first, kv.second);

    WsaGuard wsa;
    Transport t;
    if (!detail::connectAndSend(opt.method, scheme, host, port, path, opt.body, extra,
                                opt.timeout_sec, opt.verify_ssl, t, *err)) return false;
    return readFullResponse(t, opt.max_body_bytes, head, body, tooLarge, err);
}

// 把缓冲里完整行（按 '\n'）切出并回调，去掉行尾 '\r'；剩余保留在 pending
void pumpLines(std::string& pending, const std::function<void(const std::string&)>& onLine) {
    size_t pos;
    while ((pos = pending.find('\n')) != std::string::npos) {
        std::string line = pending.substr(0, pos);
        pending.erase(0, pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        onLine(line);
    }
}

// SSE 流的解入口：解码后正文一路累积，行缓冲按需跨块持久（唯一行切分点）。
struct SseSink {
    std::string& body;
    std::string& linebuf;
    const StreamCallbacks& cb;

    void feed(const char* data, std::size_t len) {
        body.append(data, len);
        if (!cb.on_line) return;
        linebuf.append(data, len);
        pumpLines(linebuf, cb.on_line);
    }

    // 尾行：linebuf 里可能还剩没有 \n 收尾的最后一行 —— 必须交出去，否则末帧被静默丢弃。
    void flushTail() {
        if (!cb.on_line || linebuf.empty()) return;
        std::string rest;
        rest.swap(linebuf);
        if (!rest.empty() && rest.back() == '\r') rest.pop_back();
        cb.on_line(rest);
    }
};

// 流读取进度：头是否已解析、是否 chunked、是否该收尾、当前块剩余字节。
struct SseProgress {
    bool      headerDone = false;
    bool      chunked = false;
    bool      doneReading = false;
    long long chunkRemain = -1;
};

// 消费 pending 里当前能处理的所有字节。返回 false = 致命（r.error 已填，调用方直接收摊）。
bool consumePending(std::string& pending, SseProgress& p, SseSink& sink,
                    const StreamCallbacks& cb, Response& r) {
    if (!p.headerDone) {
        bool tooBig = false;
        ResponseHead rh;
        if (!detail::takeResponseHead(pending, &rh, &tooBig)) {
            if (!tooBig) return true;
            r.error = "响应头超过 64KB 上限（未出现 \\r\\n\\r\\n）";
            return false;
        }
        r.status = rh.status;
        p.chunked = rh.chunked;
        p.headerDone = true;
        if (p.chunked) return true;
    }
    if (!p.chunked) {
        sink.feed(pending.data(), pending.size());
        pending.clear();
        return true;
    }
    auto feedToSink = [&](const char* d, std::size_t n) { sink.feed(d, n); };
    if (detail::pumpChunked(pending, p.chunkRemain, p.doneReading, feedToSink, cb.abort)) return true;
    r.error = "chunked 响应流解析失败（响应被截断，已收到 " + std::to_string(sink.body.size()) +
              " 字节正文）";
    r.truncated = true;
    p.doneReading = true;
    return true;
}

// 短轮询的等待间隔（毫秒）：中断延迟的上界 ≈ 该值（模型不出 token 时也能立刻收摊）。
constexpr int kPollWaitMs = 200;

// SSL 内部缓冲里还有没被读走的数据？（有 ⇒ 直接 recv，别去等 socket 可读）
bool sslHasBuffered(const Transport& t) {
#ifdef AGENT_HAVE_SSL
    return t.ssl != nullptr && SSL_pending(t.ssl) > 0;
#else
    (void)t;
    return false;
#endif
}

// 总时长预算是否已用完（budget_ms<=0 = 不限）。
bool totalTimeoutHit(std::chrono::steady_clock::time_point t0, long long budget_ms) {
    if (budget_ms <= 0) return false;
    const long long spent = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0).count();
    return spent >= budget_ms;
}

// 本次流是不是该中断？（abort 指针置位 **或** cancelled 回调说该停）。
// 🔴 cancelled 回调是关键：它让「取消」不依赖「服务端又发了一行数据」。
bool shouldStop(const StreamCallbacks& cb) {
    if (cb.abort && *cb.abort) return true;
    return cb.cancelled && cb.cancelled();
}

// 读流循环：短轮询等可读 ⇒ abort 亚秒级生效；按**总时长预算**掐断（返回 true = 被掐断）。
bool readStreamLoop(Transport& t, std::string& pending, std::string& linebuf, std::string& body,
                    SseProgress& prog, SseSink& sink, const StreamCallbacks& cb, Response& r) {
    const auto t_start = std::chrono::steady_clock::now();
    char buf[8192];
    for (;;) {
        // 🔴 中断检查排在**等数据之前**：原来它排在阻塞 recv 之后 ⇒ 读流线程卡在 recv 里
        //    ⇒ 点了取消要等模型吐下一个 token（现场：点完等半天没反应）。
        if (shouldStop(cb)) {
            if (cb.aborted) *cb.aborted = true;
            return true;
        }
        if (!sslHasBuffered(t)) {
            const int ready = detail::waitReadable(t, kPollWaitMs);
            // socket 坏了 ⇒ 收摊
            if (ready < 0) break;
            // 这一小段时间没数据 ⇒ 继续等
            if (ready == 0) {
                if (totalTimeoutHit(t_start, cb.total_timeout_ms)) return true;
                continue;
            }
        }
        const int n = t.recv(buf, sizeof(buf));
        // 对端关闭 / 真错误
        if (n <= 0) break;
        pending.append(buf, (size_t)n);
        if (!consumePending(pending, prog, sink, cb, r)) return false;
        if (prog.doneReading) break;
        if (shouldStop(cb)) {
            if (cb.aborted) *cb.aborted = true;
            return true;
        }
        if (totalTimeoutHit(t_start, cb.total_timeout_ms)) return true;
    }
    return false;
}

}  // namespace

Response postJson(const std::string& url, const std::string& jsonBody,
                  const std::string& apiKey, int timeoutSec) {
    Response r;
    std::string scheme, host, port, path;
    if (!detail::parseUrl(url, scheme, host, port, path)) {
        r.error = "不支持的 URL（仅支持 http/https）：" + url;
        return r;
    }

    WsaGuard wsa;
    Transport t;
    std::string err;
    if (!detail::connectAndSend("POST", scheme, host, port, path, jsonBody, legacyHeaders(apiKey),
                                timeoutSec, false, t, err)) {
        r.error = err;
        return r;
    }

    readAllAndFill(t, r);
    return r;
}

Response getJson(const std::string& url, const std::string& apiKey, int timeoutSec) {
    Response r;
    std::string scheme, host, port, path;
    if (!detail::parseUrl(url, scheme, host, port, path)) {
        r.error = "不支持的 URL（仅支持 http/https）：" + url;
        return r;
    }

    WsaGuard wsa;
    Transport t;
    std::string err;
    if (!detail::connectAndSend("GET", scheme, host, port, path, {}, legacyHeaders(apiKey),
                                timeoutSec, false, t, err)) {
        r.error = err;
        return r;
    }

    readAllAndFill(t, r);
    return r;
}

Response request(const std::string& url, const HttpOptions& opt) {
    Response r;
    std::string cur = url;
    for (int hop = 0; hop <= opt.max_redirects; ++hop) {
        ResponseHead head;
        std::string body, err;
        bool tooLarge = false;
        if (!fetchOnce(cur, opt, &head, &body, &tooLarge, &err)) {
            r.error = err;
            r.truncated = tooLarge;
            r.error_kind = tooLarge ? "too_large" : (err.find("超时") != std::string::npos ? "timeout" : "network");
            return r;
        }
        r.status = head.status;
        r.body = body;
        r.content_type = head.content_type;
        r.final_url = cur;
        if (!head.content_encoding.empty() && head.content_encoding != "identity") {
            r.error = "响应使用内容编码 " + head.content_encoding + "（当前不支持解码）";
            r.error_kind = "encoding";
            return r;
        }
        if (detail::isRedirectStatus(head.status) && !head.location.empty() && hop < opt.max_redirects) {
            const std::string next = detail::resolveLocation(cur, head.location);
            if (opt.redirect_guard) {
                std::string guardErr;
                if (!opt.redirect_guard(next, &guardErr)) {
                    r.error = "重定向目标被拒绝: " + guardErr;
                    r.error_kind = "redirect";
                    return r;
                }
            }
            cur = next;
            r.redirects = hop + 1;
            continue;
        }
        r.ok = (r.status >= 200 && r.status < 300);
        if (!r.ok) { fillError(r); r.error_kind = "http"; }
        return r;
    }
    r.error = "重定向次数超过上限 " + std::to_string(opt.max_redirects);
    r.error_kind = "redirect";
    return r;
}

Response postJsonStream(const std::string& url, const std::string& jsonBody,
                        const StreamCallbacks& cb) {
    Response r;
    std::string scheme, host, port, path;
    if (!detail::parseUrl(url, scheme, host, port, path)) {
        r.error = "不支持的 URL（仅支持 http/https）：" + url;
        return r;
    }

    WsaGuard wsa;
    Transport t;
    std::string err;
    if (!detail::connectAndSend("POST", scheme, host, port, path, jsonBody, legacyHeaders(cb.api_key),
                                cb.timeout_sec, false, t, err)) {
        r.error = err;
        return r;
    }

    std::string pending;
    std::string linebuf;
    std::string body;
    SseProgress prog;
    SseSink sink{body, linebuf, cb};
    const bool timed_out = readStreamLoop(t, pending, linebuf, body, prog, sink, cb, r);
    sink.flushTail();

    r.body = body;
    // 🔴 被 abort 掐断 ⇒ **不是网络失败**（是「用户取消」）：单独标 kind=cancelled，
    //    上层据此走 cancelled 收口（而不是 failed）。正文保留已收到的部分（供日志）。
    if (cb.aborted && *cb.aborted) {
        r.ok = false;
        r.truncated = true;
        r.error = "已取消";
        r.error_kind = "cancelled";
        return r;
    }
    r.ok = (r.status >= 200 && r.status < 300) && !r.truncated;
    if (!r.ok) {
        if (r.status == 0) r.error = "无响应 / 连接被关闭";
        else if (r.truncated) r.error = "HTTP " + std::to_string(r.status) + ": " + r.error;
        else if (body.empty()) r.error = "HTTP " + std::to_string(r.status);
        else r.error = "HTTP " + std::to_string(r.status) + ": " + body.substr(0, 300);
    }
    if (timed_out) {
        r.ok = false;
        r.error = "LLM 单轮生成超时（超过 " + std::to_string(cb.total_timeout_ms / 1000) +
                  " 秒仍未结束）⇒ 已中断本轮";
    }
    return r;
}

} // namespace agent::http
