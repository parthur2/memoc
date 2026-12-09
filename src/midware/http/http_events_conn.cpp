// midware/http_events_conn.cpp —— 本地事件服务器的连接层：读 HTTP 头 + 路由 + 错误响应。
// 端点：/static（静态文件，只读）+ /ws（WS 事件通道）；其余请求一律 400。
#include "http_events_platform.h"

#include "http_events.h"

#include "utils/ws/ws_handshake.h"

#include <atomic>
#include <cerrno>
#include <ctime>
#include <memory>
#include <sstream>
#include <string>

namespace midware {

// 读 HTTP 头（到 "\r\n\r\n" 为止）。超时 / 对端提前断开 / 头部过大 ⇒ false。
bool HttpEventsServer::readHttpHeader(const std::shared_ptr<Conn>& c,
                                      std::string& buf, int timeoutSec) {
    time_t deadline = time(nullptr) + timeoutSec;
    while (time(nullptr) < deadline) {
        if (c->closed.load(std::memory_order_acquire)) return false;
        const SocketHandle sock = c->sock.load(std::memory_order_acquire);
        if (sock < 0) return false;
        fd_set rfds; FD_ZERO(&rfds); FD_SET((int)sock, &rfds);
        timeval tv{1, 0};
        int rc = ::select((int)sock + 1, &rfds, nullptr, nullptr, &tv);
        if (rc < 0) {
#ifdef _WIN32
            if (WSAGetLastError() == WSAEINTR) continue;
#else
            if (errno == EINTR) continue;
#endif
            return false;
        }
        if (rc == 0) continue;
        char chunk[1024];
#ifdef _WIN32
        int n = ::recv((SOCKET)sock, chunk, sizeof(chunk), 0);
        if (n == SOCKET_ERROR) return false;
#else
        ssize_t n = ::recv((int)sock, chunk, sizeof(chunk), 0);
        if (n < 0) return false;
#endif
        if (n == 0) return false;
        buf.append(chunk, (size_t)n);
        if (buf.find("\r\n\r\n") != std::string::npos) return true;
        if (buf.size() > 16384) return false;
    }
    return false;
}

// 连接入口：读头 → 静态端点优先 → 否则必须是 WebSocket 升级 → 交给 WS 通道处理。
// 🔴 连接表的出表归 ScopedConn 守卫（作用域退出即摘表）：早前三条早退分支只 closeConn
//    不摘表 ⇒ 每个请求都在 conns_ 里留下一个僵尸 Conn（连接表泄漏）。
void HttpEventsServer::handleConnection(std::shared_ptr<Conn> c) {
    ScopedConn conn_guard(this, c);
    std::string buf;
    if (!readHttpHeader(c, buf, 5)) {
        midware::Log("[http_events] conn closed: header read fail");
        closeConn(c);
        return;
    }
    if (handleStaticRequest(c, buf)) {
        closeConn(c);
        return;
    }
    if (!ws::isWebSocketUpgrade(buf)) {
        sendErrorAndClose(c, 400, "Bad Request",
                          "400 Bad Request (only the /static and /ws endpoints are served)\n");
        closeConn(c);
        return;
    }
    handleWsConnection(c, buf);
}

// 错误响应（握手失败等）：发完即由调用方标 closed。
void HttpEventsServer::sendErrorAndClose(const std::shared_ptr<Conn>& c,
                                         int statusCode, const char* statusText,
                                         const std::string& body) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n"
        << "Content-Type: text/plain; charset=utf-8\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n"
        << "\r\n"
        << body;
    std::string resp = oss.str();
    const SocketHandle sock = c->sock.load(std::memory_order_acquire);
    if (sock >= 0) sendAll(sock, resp.data(), resp.size());
}

}  // namespace midware
