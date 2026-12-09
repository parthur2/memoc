// http_transport.cpp —— HTTP 传输层实现（socket / TLS / 响应头 / chunked）
#include "http_transport.h"

#include "ssl_root_certs.h"
#include "url_util.h"
#include "warn_log.h"

#include <atomic>
#include <mutex>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
// 调用点统一写 ::closesocket(...)，故此处不加全局作用域前缀，否则展开成 ::::close。
#define closesocket close
#endif

#ifdef AGENT_HAVE_SSL
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

namespace agent::http::detail {

namespace {

#ifdef AGENT_HAVE_SSL
// SSL_CTX + 是否真的在校验证书（系统根证书装载失败时降级为不校验并置 false）。
struct SslBundle {
    SSL_CTX* ctx = nullptr;
    bool verify_active = false;
};

// 构造一份 SSL_CTX；verify=true 时开启证书校验并导入系统根证书。
SslBundle makeSslBundle(bool verify) {
    SslBundle b;
    OPENSSL_init_ssl(OPENSSL_INIT_LOAD_SSL_STRINGS, nullptr);
    b.ctx = SSL_CTX_new(TLS_client_method());
    if (!b.ctx) return b;
    SSL_CTX_set_options(b.ctx, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3);
    if (!verify) {
        SSL_CTX_set_verify(b.ctx, SSL_VERIFY_NONE, nullptr);
        return b;
    }
    SSL_CTX_set_verify(b.ctx, SSL_VERIFY_PEER, nullptr);
    b.verify_active = loadSystemRootCerts(b.ctx);
    if (!b.verify_active) SSL_CTX_set_verify(b.ctx, SSL_VERIFY_NONE, nullptr);
    return b;
}

// 进程级 SSL_CTX（按是否校验证书分两套，惰性初始化）。
SslBundle& sslBundle(bool verify) {
    static SslBundle sNoVerify = makeSslBundle(false);
    static SslBundle sVerify = makeSslBundle(true);
    return verify ? sVerify : sNoVerify;
}
#endif  // AGENT_HAVE_SSL

}  // namespace

namespace {

/// 进程级 WSA 引用计数：WSAStartup/WSACleanup 必须成对且**进程级**配平。
/// 🔴 局部 WsaGuard 在多线程下载里会提前 WSACleanup ⇒ 把本进程其它线程正在用的
///    socket 一起关掉（分片下载表现为「下载到一半就停住不动」）。
std::atomic<int>& wsaRefCount() {
    static std::atomic<int> s_count{0};
    return s_count;
}

/// WSA 引用计数的**串行锁**。
/// 🔴 没有它会出真实的多线程故障（子 Agent 并行首访时必现）：线程 A 拿到 1 ⇒ 开始
///    WSAStartup（还没返回）；线程 B 拿到 2 ⇒ 以为别人初始化过 ⇒ 跳过 ⇒ 抢先 getaddrinfo。
std::mutex& wsaMutex() {
    static std::mutex s_mu;
    return s_mu;
}

}  // namespace

WsaGuard::WsaGuard() {
#ifdef _WIN32
    std::lock_guard<std::mutex> g(wsaMutex());
    const int n = wsaRefCount().fetch_add(1) + 1;
    if (n == 1) {
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
    }
#endif
}

WsaGuard::~WsaGuard() {
#ifdef _WIN32
    // 🔴 只有最后一个守卫析构时才 WSACleanup；中途清理会关掉别人正在用的 socket。
    std::lock_guard<std::mutex> g(wsaMutex());
    if (wsaRefCount().fetch_sub(1) == 1) {
        WSACleanup();
    }
#endif
}

bool parseUrl(const std::string& url, std::string& scheme, std::string& host,
              std::string& port, std::string& path) {
    return memoc::util::splitUrl(url, scheme, host, port, path);
}

bool isTimeoutCode(int code) {
#ifdef _WIN32
    return code == WSAETIMEDOUT || code == WSAEWOULDBLOCK;
#else
    return code == EAGAIN || code == EWOULDBLOCK;
#endif
}

int parseStatus(const std::string& head) {
    auto sp1 = head.find(' ');
    auto sp2 = sp1 == std::string::npos ? std::string::npos : head.find(' ', sp1 + 1);
    if (sp1 != std::string::npos && sp2 != std::string::npos)
        return std::atoi(head.substr(sp1 + 1, sp2 - sp1 - 1).c_str());
    return 0;
}

std::string headerValue(const std::string& head, const std::string& name) {
    std::string key = name;
    if (!key.empty() && key.back() == ':') key.pop_back();
    size_t pos = 0;
    while (pos < head.size()) {
        size_t eol = head.find('\n', pos);
        std::string line = head.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string lineKey = line.substr(0, colon);
            for (auto& c : lineKey) c = (char)std::tolower((unsigned char)c);
            if (lineKey == key) {
                size_t v = colon + 1;
                while (v < line.size() && (line[v] == ' ' || line[v] == '\t')) ++v;
                return line.substr(v);
            }
        }
        if (eol == std::string::npos) break;
        pos = eol + 1;
    }
    return std::string();
}

bool takeResponseHead(std::string& pending, ResponseHead* head, bool* tooBig) {
    constexpr std::size_t kMaxHeaderBytes = 64 * 1024;
    if (pending.size() > kMaxHeaderBytes) { *tooBig = true; return false; }
    const auto sep = pending.find("\r\n\r\n");
    if (sep == std::string::npos) return false;
    std::string raw = pending.substr(0, sep);
    head->status = parseStatus(raw);
    std::string lower = raw;
    for (auto& c : lower) c = (char)std::tolower((unsigned char)c);
    head->chunked = lower.find("transfer-encoding: chunked") != std::string::npos;
    head->location = headerValue(raw, "location");
    head->content_type = headerValue(raw, "content-type");
    head->content_encoding = headerValue(raw, "content-encoding");
    head->content_length = headerValue(raw, "content-length");
    head->accept_ranges = headerValue(raw, "accept-ranges");
    head->content_range = headerValue(raw, "content-range");
    head->etag = headerValue(raw, "etag");
    head->last_modified = headerValue(raw, "last-modified");
    pending.erase(0, sep + 4);
    return true;
}

bool pumpChunked(std::string& pending, long long& chunkRemain, bool& doneReading,
                 const std::function<void(const char*, std::size_t)>& feed,
                 const bool* abort) {
    while (!doneReading) {
        if (chunkRemain < 0) {
            while (!pending.empty() && (pending[0] == '\r' || pending[0] == '\n')) pending.erase(0, 1);
            auto pos = pending.find('\n');
            if (pos == std::string::npos) break;
            std::string line = pending.substr(0, pos);
            pending.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto semi = line.find(';');
            if (semi != std::string::npos) line.erase(semi);
            long long sz = 0;
            bool badSize = false;
            try { sz = std::stoll(line, nullptr, 16); }
            catch (...) { badSize = true; }
            if (badSize) {
                memoc::util::logWarn("HTTP chunk 长度行解析失败，响应流已截断: '" + line + "'");
                return false;
            }
            if (sz == 0) { doneReading = true; break; }
            chunkRemain = sz;
        } else {
            if ((long long)pending.size() < chunkRemain) break;
            std::string data = pending.substr(0, (size_t)chunkRemain);
            pending.erase(0, (size_t)chunkRemain);
            chunkRemain = -1;
            if (pending.size() >= 2 && pending[0] == '\r' && pending[1] == '\n') pending.erase(0, 2);
            else if (pending.size() >= 1 && pending[0] == '\n') pending.erase(0, 1);
            feed(data.data(), data.size());
            if (abort && *abort) { doneReading = true; break; }
        }
    }
    return true;
}

bool isRedirectStatus(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

Transport::~Transport() {
#ifdef AGENT_HAVE_SSL
    if (ssl) { SSL_shutdown(ssl); SSL_free(ssl); }
#endif
    if (fd != kInvalidSocket) ::closesocket(fd);
}

bool Transport::sendAll(const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
#ifdef AGENT_HAVE_SSL
        if (ssl) {
            int n = SSL_write(ssl, data + sent, (int)(len - sent));
            if (n <= 0) return false;
            sent += (size_t)n;
        } else
#endif
        {
#ifdef _WIN32
            int n = ::send(fd, data + sent, (int)(len - sent), 0);
#else
            ssize_t n = ::send(fd, data + sent, len - sent, 0);
#endif
            if (n <= 0) return false;
            sent += (size_t)n;
        }
    }
    return true;
}

int Transport::recv(char* buf, int len) {
#ifdef AGENT_HAVE_SSL
    if (ssl) return SSL_read(ssl, buf, len);
#endif
#ifdef _WIN32
    return ::recv(fd, buf, len, 0);
#else
    return (int)::recv(fd, buf, (size_t)len, 0);
#endif
}

int Transport::lastError() const {
#ifdef _WIN32
    return (int)WSAGetLastError();
#else
    return errno;
#endif
}

namespace {

/// socket 上一次错误的原始码（Windows 取 WSAGetLastError，POSIX 取 errno）。
int lastSocketError() {
#ifdef _WIN32
    return (int)WSAGetLastError();
#else
    return errno;
#endif
}

/// connect 正在进行中的错误码（跨平台各一份）。
#ifdef _WIN32
constexpr int kConnectInProgress = WSAEWOULDBLOCK;
constexpr int kConnectAlready = WSAEALREADY;
#else
constexpr int kConnectInProgress = EINPROGRESS;
constexpr int kConnectAlready = EALREADY;
#endif

/// 把 socket 设为非阻塞（connect 超时要用）。
bool setNonBlocking(Socket fd) {
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

/// 把 socket 恢复成阻塞模式（connect 走非阻塞，握手/收数据必须回到阻塞语义）。
bool setBlocking(Socket fd) {
#ifdef _WIN32
    u_long mode = 0;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) == 0;
#endif
}

/// 非阻塞 connect 的收尾：等可写，再查 SO_ERROR。
/// 参数：fd = 已发起 connect 的 socket；timeoutSec = 等待上限；err = 失败原因。
bool waitConnectDone(Socket fd, int timeoutSec, std::string& err) {
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    timeval tv;
    tv.tv_sec = timeoutSec;
    tv.tv_usec = 0;
    const int sel = select(fd + 1, nullptr, &wfds, nullptr, &tv);
    if (sel == 0) {
        err = "连接超时";
        return false;
    }
    if (sel < 0) {
        err = "连接等待失败";
        return false;
    }
    int soErr = 0;
    socklen_t len = sizeof(soErr);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len) != 0 || soErr != 0) {
        err = "无法连接";
        return false;
    }
    return true;
}

}  // namespace

Socket dialTcp(const std::string& host, const std::string& port, int timeoutSec,
               std::string& outErr) {
    struct addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        outErr = "无法解析主机 " + host + ":" + port;
        return kInvalidSocket;
    }
    Socket fd = kInvalidSocket;
    for (struct addrinfo* p = res; p; p = p->ai_next) {
        fd = (int)socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd == kInvalidSocket) continue;
        if (!setNonBlocking(fd)) {
            ::closesocket(fd);
            fd = kInvalidSocket;
            continue;
        }
        const int rc = ::connect(fd, p->ai_addr, (int)p->ai_addrlen);
        if (rc != 0) {
            const int wsa = lastSocketError();
            const bool pending = (wsa == kConnectInProgress || wsa == kConnectAlready);
            if (!pending) {
                ::closesocket(fd);
                fd = kInvalidSocket;
                continue;
            }
            std::string cerr;
            if (!waitConnectDone(fd, timeoutSec, cerr)) {
                ::closesocket(fd);
                fd = kInvalidSocket;
                continue;
            }
        }
        setBlocking(fd);
        break;
    }
    freeaddrinfo(res);
    if (fd == kInvalidSocket) outErr = "无法连接 " + host + ":" + port;
    return fd;
}

void applySocketTimeout(Socket fd, int timeoutSec) {
#ifdef _WIN32
    DWORD to = (DWORD)(timeoutSec * 1000);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof(to));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof(to));
#else
    struct timeval tv;
    tv.tv_sec = timeoutSec;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

// 等 socket 可读（短轮询）。返回 1=可读 / 0=超时 / -1=出错。
// 🔴 用 poll 而不是改 SO_RCVTIMEO：SO_RCVTIMEO 超时后 socket 状态不确定，
//    可能丢掉已到达但未读取的数据 ⇒ 流式响应会丢 chunk。
int waitReadable(Transport& t, int timeoutMs) {
    if (t.fd == kInvalidSocket) return -1;
#ifdef _WIN32
    WSAPOLLFD pfd;
    pfd.fd = t.fd;
    pfd.events = POLLRDNORM;
    pfd.revents = 0;
    const int rc = WSAPoll(&pfd, 1, timeoutMs);
#else
    struct pollfd pfd;
    pfd.fd = t.fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    const int rc = ::poll(&pfd, 1, timeoutMs);
#endif
    if (rc > 0) return 1;
    if (rc == 0) return 0;
    // EINTR（被信号打断）⇒ 当作超时重来；其它错误 ⇒ socket 坏了。
#ifdef _WIN32
    if (lastSocketError() == WSAEINTR) return 0;
#else
    if (lastSocketError() == EINTR) return 0;
#endif
    return -1;
}

bool tlsHandshake(const std::string& scheme, const std::string& host, const std::string& port,
                  bool verify, Transport& out, std::string& outErr) {
    // 🔴 契约：本函数**不拥有** out.fd（socket 是 connectAndSend 建的）⇒ 失败时只管 SSL 对象，
    //    绝不能把 fd 作废（作废 = 谁都关不掉 ⇒ socket 句柄 + TCP 连接一起漏）。
#ifdef AGENT_HAVE_SSL
    if (scheme != "https") return true;
    SslBundle& bundle = sslBundle(verify);
    if (!bundle.ctx) { outErr = "SSL 初始化失败"; return false; }
    SSL* ssl = SSL_new(bundle.ctx);
    if (!ssl) { outErr = "SSL 初始化失败"; return false; }
    SSL_set_fd(ssl, (int)out.fd);
    SSL_set_tlsext_host_name(ssl, host.c_str());
    if (bundle.verify_active) {
        X509_VERIFY_PARAM* param = SSL_get0_param(ssl);
        X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        if (!X509_VERIFY_PARAM_set1_host(param, host.c_str(), 0)) {
            outErr = "无法设置证书主机名校验: " + host;
            SSL_free(ssl);
            return false;
        }
    }
    int hr = SSL_connect(ssl);
    if (hr == 1) { out.ssl = ssl; return true; }
    int sslErr = SSL_get_error(ssl, hr);
    char errBuf[256] = {0};
    unsigned long e = ERR_get_error();
    if (e) ERR_error_string_n(e, errBuf, sizeof(errBuf));
    unsigned long vr = bundle.verify_active ? SSL_get_verify_result(ssl) : X509_V_OK;
    outErr = "TLS 握手失败: " + host + ":" + port
           + " (ssl_err=" + std::to_string(sslErr)
           + (errBuf[0] ? std::string(" ").append(errBuf) : std::string()) + ")";
    if (vr != X509_V_OK)
        outErr += " (证书校验失败: " + std::string(X509_verify_cert_error_string(vr)) + ")";
    if (sslErr == SSL_ERROR_SSL && !errBuf[0]) {
        unsigned long e2 = ERR_peek_last_error();
        if (e2) { ERR_error_string_n(e2, errBuf, sizeof(errBuf)); outErr += std::string(" ").append(errBuf); }
    }
    SSL_free(ssl);
    return false;
#else
    if (scheme != "https") return true;
    outErr = "HTTPS 未启用：本构建未链接 OpenSSL（AGENT_HAVE_SSL 未定义）";
    return false;
#endif
}

std::string buildRequest(const std::string& method, const std::string& host,
                         const std::string& port, const std::string& path,
                         const std::vector<std::pair<std::string, std::string>>& extra,
                         const std::string& body) {
    std::string req;
    req += method + " " + path + " HTTP/1.1\r\n";
    req += "Host: " + host + ":" + port + "\r\n";
    for (const auto& kv : extra) {
        if (kv.first.empty()) continue;
        req += kv.first + ": " + kv.second + "\r\n";
    }
    if (method != "GET") {
        req += "Content-Type: application/json\r\n";
        req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    req += "Connection: close\r\n\r\n";
    req += body;
    return req;
}

bool connectAndSend(const std::string& method, const std::string& scheme, const std::string& host,
                    const std::string& port, const std::string& path,
                    const std::string& body,
                    const std::vector<std::pair<std::string, std::string>>& extra,
                    int timeoutSec, bool verify, Transport& out, std::string& outErr) {
    Socket fd = dialTcp(host, port, timeoutSec, outErr);
    if (fd == kInvalidSocket) return false;
    applySocketTimeout(fd, timeoutSec);
    out.fd = fd;

    if (!tlsHandshake(scheme, host, port, verify, out, outErr)) {
        // 🔴 握手失败 ⇒ socket 归这里关（tlsHandshake 不拥有 fd）⇒ 不关就是句柄 + TCP 连接一起漏。
        if (out.fd != kInvalidSocket) {
            ::closesocket(out.fd);
            out.fd = kInvalidSocket;
        }
        return false;
    }

    const std::string req = buildRequest(method, host, port, path, extra, body);
    if (!out.sendAll(req.data(), req.size())) {
        outErr = "发送失败";
        return false;
    }
    return true;
}

std::string resolveLocation(const std::string& base, const std::string& loc) {
    if (loc.rfind("http://", 0) == 0 || loc.rfind("https://", 0) == 0) return loc;
    std::string scheme, host, port, path;
    if (!parseUrl(base, scheme, host, port, path)) return loc;
    if (loc.rfind("//", 0) == 0) return scheme + ":" + loc;
    if (loc.empty()) return base;
    if (loc[0] == '/') return scheme + "://" + host + ":" + port + loc;
    size_t slash = path.rfind('/');
    std::string dir = slash == std::string::npos ? "/" : path.substr(0, slash + 1);
    return scheme + "://" + host + ":" + port + dir + loc;
}

}  // namespace agent::http::detail
