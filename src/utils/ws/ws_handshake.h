// ws_handshake.h —— RFC 6455 握手（WS 传输层基础件）
// 口径：Origin 校验统一走 src/midware/http/http_origin.h::originAllowed（WS 通道唯一一份）。
#pragma once

#include <string>

namespace midware {
namespace ws {

// Sec-WebSocket-Accept = base64(SHA1(secWebSocketKey + RFC GUID))
// secWebSocketKey: 客户端送来的 Sec-WebSocket-Key（必须先校验它存在）
std::string computeAcceptKey(const std::string& secWebSocketKey);

// 是否为 WebSocket 升级请求（要求头里有 Upgrade: websocket，大小写不敏感）
bool isWebSocketUpgrade(const std::string& headerBlock);

// 握手请求解析结果
struct HandshakeRequest {
    std::string method;               // 请求方法（RFC 6455 只允许 GET）
    std::string path;                 // 请求路径（不含 query）
    std::string secWebSocketKey;      // Sec-WebSocket-Key
    std::string secWebSocketVersion;  // Sec-WebSocket-Version（RFC 要求 13，由调用方判）
    std::string origin;               // Origin
    std::string query;                // 请求 query（不含 '?'，没有则空）
};

// 解析握手请求（首行请求行 + 头）
// headerBlock: 原始 HTTP 头块；out: 解析结果；err: 失败原因
// 返回 false = 请求结构不合法（err 非空）；返回 true 时 secWebSocketKey 必定非空
bool parseHandshakeRequest(const std::string& headerBlock, HandshakeRequest& out, std::string& err);

// 拼完整的 HTTP 101 响应字节串（含 Sec-WebSocket-Accept）
std::string buildHandshakeResponse(const std::string& acceptKey);

}  // namespace ws
}  // namespace midware
