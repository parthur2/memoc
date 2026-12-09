// midware/http_events_static_serve.cpp —— 静态文件端点（/static）的应答：校验令牌 + 回文件内容。
// 与 http_events_static.cpp 分开：本 TU 依赖 HttpEventsServer（socket 收尾），纯函数层不含它。
#include "http_events_platform.h"

#include "http_events.h"

#include "http_events_static.h"
#include "http_origin.h"

#include "utils/support/path_util.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace midware {

namespace fs = std::filesystem;

// 静态端点：校验令牌 → 取 path → 绝对路径判定 → 交发文件层。非 /static 请求返回 false。
bool HttpEventsServer::handleStaticRequest(const std::shared_ptr<Conn>& c,
                                           const std::string& headerBuf) {
    httpstatic::StaticRequest req;
    if (!httpstatic::parseStaticRequest(headerBuf, req)) return false;
    std::string token;
    if (!midware::queryParam(req.query, "token", token) || token != wsToken()) {
        sendErrorAndClose(c, 401, "Unauthorized", "401 Unauthorized (invalid static token)\n");
        return true;
    }
    std::string raw_path;
    if (!midware::queryParam(req.query, "path", raw_path)) {
        sendErrorAndClose(c, 400, "Bad Request", "400 Bad Request (missing path parameter)\n");
        return true;
    }
    const std::string file_path = httpstatic::urlDecode(raw_path);
    if (!memoc::util::utf8Path(file_path).is_absolute()) {
        sendErrorAndClose(c, 400, "Bad Request", "400 Bad Request (path must be absolute)\n");
        return true;
    }
    return sendStaticFile(c, file_path, req.method == "HEAD");
}

// 发静态文件：不存在 ⇒ 404；是目录 ⇒ 403；打不开 ⇒ 500；正常 ⇒ 200 + 头 + 文件内容。
bool HttpEventsServer::sendStaticFile(const std::shared_ptr<Conn>& c,
                                       const std::string& file_path,
                                       bool head_only) {
    const fs::path fp = memoc::util::utf8Path(file_path);
    std::error_code ec;
    if (!fs::exists(fp, ec)) {
        sendErrorAndClose(c, 404, "Not Found", "404 Not Found (no such file)\n");
        return true;
    }
    if (fs::is_directory(fp, ec)) {
        sendErrorAndClose(c, 403, "Forbidden", "403 Forbidden (path is not a file)\n");
        return true;
    }
    const std::uintmax_t size = fs::file_size(fp, ec);
    if (ec) {
        sendErrorAndClose(c, 500, "Internal Server Error", "500 Internal Server Error (cannot stat file)\n");
        return true;
    }
    std::ifstream in(fp, std::ios::binary);
    if (!in) {
        sendErrorAndClose(c, 500, "Internal Server Error", "500 Internal Server Error (cannot open file)\n");
        return true;
    }
    std::ostringstream oss;
    oss << "HTTP/1.1 200 OK\r\n"
        << "Content-Type: " << httpstatic::mimeTypeFor(file_path) << "\r\n"
        << "Content-Length: " << size << "\r\n"
        << "Connection: close\r\n\r\n";
    const std::string head = oss.str();
    const SocketHandle sock = c->sock.load(std::memory_order_acquire);
    if (sock < 0 || !sendAll(sock, head.data(), head.size())) return true;
    if (head_only) return true;
    std::vector<char> buf(64 * 1024);
    while (in) {
        in.read(buf.data(), (std::streamsize)buf.size());
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        if (!sendAll(sock, buf.data(), (size_t)got)) break;
    }
    midware::Log("[http_events] static %s bytes=%llu", file_path.c_str(), (unsigned long long)size);
    return true;
}

}  // namespace midware
