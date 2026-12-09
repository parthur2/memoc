// midware/http_events.cpp —— memoc 本地事件服务器（WS 事件通道）：生命周期 + 事件广播
// 🔴 只剩 WS 一条通道（SSE 兜底已于 2026-10-25 整块删除）。
#include "http_events_platform.h"

#include "http_events.h"

#include "http_origin.h"

#include "utils/ws/ws_frame.h"
#include "utils/ws/ws_protocol.h"
#include "utils/ws/ws_stream.h"
#include "utils/support/thread_guard.h"

#include <algorithm>  // std::remove（removeConn 摘 conns_）
#include <atomic>
#include <cctype>    // std::tolower（normalize_loopback）
#include <cerrno>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace midware {

// ==================== 平台 init / cleanup ====================

bool HttpEventsServer::platformInit() {
#ifdef _WIN32
    WSADATA wsa;
    int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (rc != 0) {
        WriteErrorLog("[http_events] WSAStartup failed rc=%d", rc);
        return false;
    }
    return true;
#else
    signal(SIGPIPE, SIG_IGN);
    return true;
#endif
}

void HttpEventsServer::platformCleanup() {
#ifdef _WIN32
    WSACleanup();
#else
    signal(SIGPIPE, SIG_DFL);
#endif
}

void HttpEventsServer::closeSocket(SocketHandle s) {
    if (s < 0) return;
#ifdef _WIN32
    ::closesocket((SOCKET)s);
#else
    ::close((int)s);
#endif
}

bool HttpEventsServer::sendAll(SocketHandle s, const char* data, size_t len) {
    if (s < 0) return false;
    size_t off = 0;
    while (off < len) {
#ifdef _WIN32
        int n = ::send((SOCKET)s, data + off, (int)(len - off), 0);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEINTR || err == WSAEWOULDBLOCK) continue;
            return false;
        }
#else
        ssize_t n = ::send((int)s, data + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
#endif
        if (n == 0) return false;
        off += (size_t)n;
    }
    return true;
}

// ==================== 单例 ====================

HttpEventsServer& HttpEventsServer::instance() {
    static HttpEventsServer inst;
    return inst;
}

HttpEventsServer::~HttpEventsServer() {
    stop();
}

// ==================== start / stop / boundPort ====================

namespace {

// 解析 "host:port" 字符串。port 段空或非数字 → 用 fallback。
std::pair<std::string, int> parse_bind_addr(const std::string& bind_addr) {
    auto colon = bind_addr.rfind(':');
    if (colon == std::string::npos) return {"", -1};
    std::string host = bind_addr.substr(0, colon);
    std::string portStr = bind_addr.substr(colon + 1);
    int port = -1;
    if (portStr.empty()) return {"", -1};
    try { port = std::stoi(portStr); }
    catch (...) { return {"", -1}; }
    if (port < 0 || port > 65535) return {"", -1};
    return {host, port};
}

// 安全只接收 loopback 地址字符串（127.0.0.1 / localhost）；非 loopback 返回空串。
std::string normalize_loopback(const std::string& host) {
    std::string h = host;
    while (!h.empty() && (h.front() == ' ' || h.front() == '\t')) h.erase(h.begin());
    while (!h.empty() && (h.back() == ' ' || h.back() == '\t')) h.pop_back();
    std::string low = h;
    for (auto& c : low) c = (char)std::tolower((unsigned char)c);
    if (low == "127.0.0.1" || low == "localhost" || low == "::1") return "127.0.0.1";
    return "";
}

} // anonymous（bind_and_listen 之前先关 anon namespace —— 它是 HttpEventsServer static 成员）

// ==================== bind_and_listen 拆 3 步 ====================
// 步骤 (1)：socket() + setsockopt(REUSEADDR / TCP_NODELAY)。失败返回 -1。
HttpEventsServer::SocketHandle HttpEventsServer::createListenSocket(int family) {
    using SH = HttpEventsServer::SocketHandle;
    SH s = (SH)::socket(family, SOCK_STREAM, 0);
    if (s < 0) {
        WriteErrorLog("[http_events] socket() failed errno=%d", errno);
        return -1;
    }
    int yes = 1;
    ::setsockopt((int)s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));
    ::setsockopt((int)s, IPPROTO_TCP, TCP_NODELAY, (const char*)&yes, sizeof(yes));
    return s;
}

// 步骤 (2)：按 host 拼 sockaddr_storage（IPv4 / IPv6）；失败返回 0（slen=0）。
// 用 void* 缓冲：调用方（http_events.h）只看到 void*，sockaddr_storage 真正类型由本 TU 知道。
int HttpEventsServer::buildSockaddrStorage(const std::string& host, int port,
                                            void* ssBuf, size_t ssBufSize,
                                            int& outFamily, size_t& outLen) {
    if (ssBufSize < sizeof(sockaddr_storage)) return 0;
    auto& ss = *reinterpret_cast<sockaddr_storage*>(ssBuf);
    std::memset(&ss, 0, sizeof(ss));
    if (host.find(':') == std::string::npos) {
        sockaddr_in* a = reinterpret_cast<sockaddr_in*>(&ss);
        a->sin_family = AF_INET;
        a->sin_port = htons((uint16_t)port);
        if (::inet_pton(AF_INET, host.c_str(), &a->sin_addr) != 1) {
            WriteErrorLog("[http_events] inet_pton(AF_INET %s) failed", host.c_str());
            return 0;
        }
        outLen = sizeof(sockaddr_in);
        outFamily = AF_INET;
        return AF_INET;
    }
    sockaddr_in6* a = reinterpret_cast<sockaddr_in6*>(&ss);
    a->sin6_family = AF_INET6;
    a->sin6_port = htons((uint16_t)port);
    if (::inet_pton(AF_INET6, host.c_str(), &a->sin6_addr) != 1) {
        WriteErrorLog("[http_events] inet_pton(AF_INET6 %s) failed", host.c_str());
        return 0;
    }
    outLen = sizeof(sockaddr_in6);
    outFamily = AF_INET6;
    return AF_INET6;
}

// 步骤 (3)：bind + listen + getsockname。失败返回 -1。
// addrBuf 在本 TU 内部 cast 回 sockaddr_storage（gethost 看到的只是字节缓冲）。
int HttpEventsServer::bindListenAndGetPort(HttpEventsServer::SocketHandle sock,
                                           const std::string& host, int port,
                                           const void* addrBuf, size_t addrLen,
                                           int& outPort) {
    const sockaddr* addr = reinterpret_cast<const sockaddr*>(addrBuf);
    if (::bind((int)sock, addr, (socklen_t)addrLen) < 0) {
        WriteErrorLog("[http_events] bind(%s:%d) failed errno=%d", host.c_str(), port, errno);
        return -1;
    }
    if (::listen((int)sock, 16) < 0) {
        WriteErrorLog("[http_events] listen failed errno=%d", errno);
        return -1;
    }
    sockaddr_storage bound{};
    socklen_t blen = sizeof(bound);
    if (::getsockname((int)sock, (sockaddr*)&bound, &blen) == 0) {
        if (bound.ss_family == AF_INET) {
            outPort = ntohs(((sockaddr_in*)&bound)->sin_port);
        } else if (bound.ss_family == AF_INET6) {
            outPort = ntohs(((sockaddr_in6*)&bound)->sin6_port);
        }
    } else {
        outPort = port;
    }
    return 0;
}

// 建 socket + bind + listen + getsockname 拿实际端口。失败返回 -1。
HttpEventsServer::SocketHandle HttpEventsServer::bind_and_listen(const std::string& host, int port,
                                                                  int& outPort) {
    int family = (host.find(':') != std::string::npos) ? AF_INET6 : AF_INET;
    SocketHandle s = createListenSocket(family);
    if (s < 0) return -1;

    sockaddr_storage ss{};
    size_t slen = 0;
    int builtFamily = AF_UNSPEC;
    int built = buildSockaddrStorage(host, port, &ss, sizeof(ss), builtFamily, slen);
    if (built == 0 || built != family) {
        closeSocket(s);
        return -1;
    }
    if (bindListenAndGetPort(s, host, port, &ss, slen, outPort) < 0) {
        closeSocket(s);
        return -1;
    }
    return s;
}

    // 幂等：已启动则不重复
bool HttpEventsServer::start(const std::string& bind_addr) {
    if (accept_running_.load(std::memory_order_acquire)) return true;

    auto [host, port] = parse_bind_addr(bind_addr);
    if (host.empty()) {
        WriteErrorLog("[http_events] start: 无效 bind_addr=%s", bind_addr.c_str());
        return false;
    }
    std::string safeHost = normalize_loopback(host);
    if (safeHost.empty()) {
        safeHost = "127.0.0.1";
        WriteErrorLog("[http_events] 非 loopback host=%s → 绑 127.0.0.1（安全回落）", host.c_str());
    }

    if (!platform_inited_) {
        if (!platformInit()) return false;
        platform_inited_ = true;
    }

    int portOut = port;
    SocketHandle s = bind_and_listen(safeHost, port, portOut);
    if (s < 0) {
        if (platform_inited_) { platformCleanup(); platform_inited_ = false; }
        return false;
    }

    listen_sock_ = s;
    listen_open_.store(true, std::memory_order_release);
    bound_port_.store(portOut, std::memory_order_release);

    // 握手令牌：每次启动随机生成（WS 通道的能力凭证，见 http_origin.h）。
    {
        std::lock_guard<std::mutex> g(ws_token_mu_);
        ws_token_ = midware::makeHandshakeToken();
    }

    spawnAcceptThread();
    accept_running_.store(true, std::memory_order_release);

    midware::Log("[http_events] listening on http://127.0.0.1:%d/ (bind=%s:%d)",
                 portOut, safeHost.c_str(), port);
    return true;
}

// 起 accept 线程：线程体异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
void HttpEventsServer::spawnAcceptThread() {
    accept_thread_ = std::thread([this] {
        memoc::util::thread_guard::Context gctx;
        gctx.module = "http_accept";
        memoc::util::thread_guard::run(gctx, [this] { acceptLoop(); },
            [](const std::string& module, const std::string& what) {
                WriteErrorLog("[%s] accept 线程异常已兜住（进程未崩）: %s",
                              module.c_str(), what.c_str());
            });
    });
}

// ==================== stop 拆 4 步 ====================

// 步骤 (1)：关闭 listen socket —— 让 accept 阻塞立即返回 -1。
void HttpEventsServer::closeListenSocket(HttpEventsServer* self) {
    if (self->listen_sock_ < 0) return;
#ifdef _WIN32
    ::shutdown((SOCKET)self->listen_sock_, SD_BOTH);
#else
    ::shutdown((int)self->listen_sock_, SHUT_RDWR);
#endif
    HttpEventsServer::closeSocket(self->listen_sock_);
    self->listen_sock_ = -1;
}

// 步骤 (2)：shutdown + close 所有 conn；连接线程 detach 自然退出循环，stop() 不 join。
void HttpEventsServer::shutdownAllConns(HttpEventsServer* self) {
    std::vector<std::shared_ptr<HttpEventsServer::Conn>> to_close;
    {
        std::lock_guard<std::mutex> g(self->conns_mu_);
        for (auto& c : self->conns_) {
            c->closed.store(true, std::memory_order_release);
            to_close.push_back(c);
        }
    }
    for (auto& c : to_close) {
        // closeConn 内部用 exchange ⇒ 与「连接自己收尾」并发也不会双重 close。
        self->closeConn(c);
    }
}

// 步骤 (3)：清空注册表（conns_ / sid_subs_），bound_port 归 0。
void HttpEventsServer::clearRegistries(HttpEventsServer* self) {
    {
        std::lock_guard<std::mutex> g(self->conns_mu_);
        self->conns_.clear();
    }
    {
        std::lock_guard<std::mutex> g(self->subs_mu_);
        self->sid_subs_.clear();
    }
    self->bound_port_.store(0, std::memory_order_release);
}

// 步骤 (4)：join accept 线程 + WSAStartup / WSACleanup 配对 + 停止日志。
void HttpEventsServer::finalCleanup(HttpEventsServer* self) {
    if (self->accept_thread_.joinable()) self->accept_thread_.join();
    self->accept_running_.store(false, std::memory_order_release);
    if (self->platform_inited_) {
        self->platformCleanup();
        self->platform_inited_ = false;
    }
    midware::Log("[http_events] stopped");
}

    // 幂等：listen_open_ exchange false，若原本已关则直接 return。
void HttpEventsServer::stop() {
    bool wasOpen = listen_open_.exchange(false, std::memory_order_acq_rel);
    if (!wasOpen) return;
    closeListenSocket(this);
    shutdownAllConns(this);
    clearRegistries(this);
    finalCleanup(this);
}

int HttpEventsServer::boundPort() const {
    return bound_port_.load(std::memory_order_acquire);
}

// 当前登记的连接数（诊断口）：连接用完即从 conns_ 摘掉 ⇒ 稳态应为 0。
size_t HttpEventsServer::connCount() {
    std::lock_guard<std::mutex> g(conns_mu_);
    return conns_.size();
}

std::string HttpEventsServer::wsToken() const {
    std::lock_guard<std::mutex> g(ws_token_mu_);
    return ws_token_;
}

// 关闭一条连接的 socket：取出即作废（exchange）⇒ 只成功一次 ⇒ 并发安全。
// 顺带把 closed 置 true，让读循环 / 写线程立刻收工。
void HttpEventsServer::closeConn(const std::shared_ptr<Conn>& c) {
    if (!c) return;
    c->closed.store(true, std::memory_order_release);
    const SocketHandle s = c->sock.exchange(-1);
    if (s < 0) return;
#ifdef _WIN32
    ::shutdown((SOCKET)s, SD_BOTH);
#else
    ::shutdown((int)s, SHUT_RDWR);
#endif
    closeSocket(s);
    c->wsCv.notify_all();
}

// ==================== publishEvent（WS 通道出口）====================
//
// 事件先写 per-sid 环形缓冲分配 seq（⇒ 断线可按 seq 续传），再分发给订阅了该 sid 的 WS 连接。
void HttpEventsServer::publishEvent(const std::string& session_id, const std::string& ev_json) {
    if (!accept_running_.load(std::memory_order_acquire)) return;
    if (session_id.empty() || ev_json.empty()) return;
    const long long seq = ws_stream_.publish(session_id, ev_json);
    for (const auto& c : subscribersOf(session_id)) {
        const std::string env = ws::makeEvent(session_id, seq, ev_json);
        enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, env));
    }
}

// 广播一帧给所有连接（进程级快照）。
// 🔴 不走 sid_subs_（那是 per-sid 事件的分发表）⇒ 直接遍历 conns_。
void HttpEventsServer::broadcastFrame(const std::string& frame) {
    if (!accept_running_.load(std::memory_order_acquire)) return;
    if (frame.empty()) return;
    std::vector<std::shared_ptr<Conn>> targets;
    {
        std::lock_guard<std::mutex> g(conns_mu_);
        targets = conns_;
    }
    const std::string env = ws::encodeFrame(ws::Opcode::Text, frame);
    for (const auto& c : targets) enqueueFrame(c, env);
}

// 订阅了 sid 的连接快照。
std::vector<std::shared_ptr<HttpEventsServer::Conn>>
HttpEventsServer::subscribersOf(const std::string& sid) {
    std::vector<std::shared_ptr<Conn>> targets;
    std::lock_guard<std::mutex> g(subs_mu_);
    auto it = sid_subs_.find(sid);
    if (it == sid_subs_.end()) return targets;
    targets.assign(it->second.begin(), it->second.end());
    return targets;
}

// 往队列塞一帧；超软上限丢最旧的。WS 连接顺带唤醒写线程。
void HttpEventsServer::enqueueFrame(const std::shared_ptr<Conn>& c, const std::string& frame) {
    {
        std::lock_guard<std::mutex> g(c->mu);
        if (c->closed.load(std::memory_order_acquire)) return;
        c->queue.push_back(frame);
        c->queueBytes += frame.size();
        while (c->queue.size() > kMaxQueueFrames ||
               (c->queueBytes > kMaxQueueBytes && c->queue.size() > 1)) {
            c->queueBytes -= c->queue.front().size();
            c->queue.pop_front();
            ++c->dropped;
        }
    }
    c->wsCv.notify_one();
}

// 连接收尾：从 sid_subs_ / conns_ 两处摘掉这条连接。
// 🔴 必须调：sid_subs_ 存的是 shared_ptr，不摘 ⇒ 连接关了也不析构 ⇒ 每次刷新页面
//    都在表里永久留下一个僵尸 Conn（还带着 socket 句柄和待发队列）。
void HttpEventsServer::removeConn(const std::shared_ptr<Conn>& c) {
    if (!c) return;
    std::unordered_set<std::string> sids;
    {
        std::lock_guard<std::mutex> g(c->mu);
        sids = c->subs;
    }
    {
        std::lock_guard<std::mutex> g(subs_mu_);
        for (const auto& sid : sids) {
            auto it = sid_subs_.find(sid);
            if (it == sid_subs_.end()) continue;
            it->second.erase(c);
            if (it->second.empty()) sid_subs_.erase(it);
        }
    }
    {
        std::lock_guard<std::mutex> g(conns_mu_);
        conns_.erase(std::remove(conns_.begin(), conns_.end(), c), conns_.end());
    }
}

// 会话结束 ⇒ 清掉该 sid 的环形缓冲内容（释放内存；不重置 seq 计数器）。
void HttpEventsServer::clearSessionStream(const std::string& session_id) {
    if (session_id.empty()) return;
    ws_stream_.clear(session_id);
}

// ==================== 事件通道模式（WS 主 / CEF 桥兜底）====================

void HttpEventsServer::setEventChannel(EventChannel ch) {
    event_channel_.store(static_cast<int>(ch), std::memory_order_release);
    midware::Log("[http_events] event channel = %s",
                 ch == EventChannel::Ws ? "ws" : "cef");
}

HttpEventsServer::EventChannel HttpEventsServer::eventChannel() const {
    return static_cast<EventChannel>(event_channel_.load(std::memory_order_acquire));
}

// ==================== WS 参数下发 ====================

void HttpEventsServer::configureWsBuffer(size_t maxFrames, size_t maxBytes) {
    ws_stream_.configure(maxFrames, maxBytes);
    midware::Log("[http_events] ws buffer maxFrames=%zu maxBytes=%zu", maxFrames, maxBytes);
}

void HttpEventsServer::setWsPingIntervalSec(int sec) {
    ws_ping_sec_.store(sec, std::memory_order_release);
}

void HttpEventsServer::setWsIdleTimeoutSec(int sec) {
    ws_idle_timeout_sec_.store(sec, std::memory_order_release);
    midware::Log("[http_events] ws idle timeout = %ds", sec);
}

// accept 线程主循环（监听 listen_sock_，每 accept 一个连接 spawn 一个线程）
void HttpEventsServer::acceptLoop() {
    while (listen_open_.load(std::memory_order_acquire)) {
        sockaddr_storage client{};
        socklen_t clen = sizeof(client);
        int clientSock = (int)::accept((int)listen_sock_, (sockaddr*)&client, &clen);
        if (clientSock < 0) {
#ifdef _WIN32
            int err = WSAGetLastError();
            if (err == WSAEINTR) continue;
            if (!listen_open_.load(std::memory_order_acquire)) break;
            WriteErrorLog("[http_events] accept failed err=%d", err);
#else
            if (errno == EINTR) continue;
            if (errno == EBADF || errno == EINVAL) break;
            WriteErrorLog("[http_events] accept failed errno=%d", errno);
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        int yes = 1;
        ::setsockopt(clientSock, IPPROTO_TCP, TCP_NODELAY, (const char*)&yes, sizeof(yes));
        auto conn = std::make_shared<Conn>();
        conn->sock.store((intptr_t)clientSock);
        {
            std::lock_guard<std::mutex> g(conns_mu_);
            conns_.push_back(conn);
        }
        // 🔴 同上：连接处理线程异常必须兜住（否则整个进程崩）。
        std::thread([this, conn] {
            memoc::util::thread_guard::Context gctx;
            gctx.module = "http_conn";
            memoc::util::thread_guard::run(gctx, [this, conn] { handleConnection(conn); },
                [](const std::string& module, const std::string& what) {
                    WriteErrorLog("[%s] 连接线程异常已兜住（进程未崩）: %s",
                                  module.c_str(), what.c_str());
                });
        }).detach();
    }
}

} // namespace midware
