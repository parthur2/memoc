// http_transport.h —— HTTP 传输层内部件：socket / TLS / 响应头解析 / chunked 解码
// 供 http_client（整包请求）与 http_stream（流式下载）共用，避免两套超时与 TLS 口径。
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

#ifdef AGENT_HAVE_SSL
#include <openssl/ssl.h>
#endif

namespace agent::http::detail {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket kInvalidSocket = INVALID_SOCKET;
#else
using Socket = int;
constexpr Socket kInvalidSocket = -1;
#endif

/// Winsock 初始化守卫（Windows 专用；POSIX 下是空壳）。
struct WsaGuard {
    WsaGuard();
    ~WsaGuard();
    WsaGuard(const WsaGuard&) = delete;
    WsaGuard& operator=(const WsaGuard&) = delete;
};

/// 响应头解析结果（整包请求与流式下载共用同一份口径）。
struct ResponseHead {
    int status = 0;
    bool chunked = false;
    std::string location;
    std::string content_type;
    std::string content_encoding;
    std::string content_length;   ///< 原始头值（空 = 服务端没给）
    std::string accept_ranges;     ///< 原始头值（"bytes" = 支持 Range）
    std::string content_range;     ///< 原始头值（"bytes 0-0/12345"）
    std::string etag;
    std::string last_modified;
};

bool parseUrl(const std::string& url, std::string& scheme, std::string& host,
              std::string& port, std::string& path);
int parseStatus(const std::string& head);
/// 取某个响应头的值：头名大小写不敏感，**值保持原样**（Location / ETag 等值大小写敏感）。
std::string headerValue(const std::string& head, const std::string& name);
bool takeResponseHead(std::string& pending, ResponseHead* head, bool* tooBig);
bool pumpChunked(std::string& pending, long long& chunkRemain, bool& doneReading,
                 const std::function<void(const char*, std::size_t)>& feed,
                 const bool* abort);
bool isRedirectStatus(int status);
bool isTimeoutCode(int code);
std::string resolveLocation(const std::string& base, const std::string& loc);

/// 一个已连接的传输通道：裸 socket，可选叠加 TLS。
struct Transport {
    Socket fd = kInvalidSocket;
#ifdef AGENT_HAVE_SSL
    SSL* ssl = nullptr;
#endif
    ~Transport();
    Transport() = default;
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;

    bool sendAll(const char* data, size_t len);
    int recv(char* buf, int len);
    int lastError() const;
};

/// 连到 host:port；timeoutSec = 连接超时（秒，避免不可达地址拖死整个任务）。
Socket dialTcp(const std::string& host, const std::string& port, int timeoutSec,
               std::string& outErr);
void applySocketTimeout(Socket fd, int timeoutSec);
/// 等 socket 可读；返回 1 = 可读（可立刻 recv）/ 0 = 超时（没数据，可继续等）/ -1 = 出错。
/// 🔴 为什么需要：流式读里若「先阻塞 recv 再查 abort」，取消要等到服务端再发一行
///    （模型思考时可能几十秒不出 token）⇒ 点了取消半天没反应。短轮询等可读才能亚秒级中断。
///    不用改 SO_RCVTIMEO：超时后的 socket 状态不确定，可能丢已到达的数据。
int waitReadable(Transport& t, int timeoutMs);
bool tlsHandshake(const std::string& scheme, const std::string& host, const std::string& port,
                  bool verify, Transport& out, std::string& outErr);

/// 组装请求行 + 头 + body；GET 不带 Content-Type / Content-Length。
std::string buildRequest(const std::string& method, const std::string& host,
                         const std::string& port, const std::string& path,
                         const std::vector<std::pair<std::string, std::string>>& extra,
                         const std::string& body);

/// 连接（必要时 TLS 握手）并发送完整请求；成功填 out 返回 true。
bool connectAndSend(const std::string& method, const std::string& scheme, const std::string& host,
                    const std::string& port, const std::string& path,
                    const std::string& body,
                    const std::vector<std::pair<std::string, std::string>>& extra,
                    int timeoutSec, bool verify, Transport& out, std::string& outErr);

}  // namespace agent::http::detail
