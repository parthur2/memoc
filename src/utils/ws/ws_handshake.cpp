// ws_handshake.cpp —— RFC 6455 握手实现（自带最小 SHA-1 + base64，零外部依赖）
#include "ws_handshake.h"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <vector>

namespace midware {
namespace ws {
namespace {

// RFC 6455 §1.3 的全局 GUID
const char* kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

uint32_t rol32(uint32_t v, int bits) {
    return (v << bits) | (v >> (32 - bits));
}

// 处理一个 64 字节块（就地更新 h[0..4]）
void sha1Block(const uint8_t* p, uint32_t h[5]) {
    uint32_t w[80];
    for (int t = 0; t < 16; ++t) {
        w[t] = ((uint32_t)p[t * 4] << 24) | ((uint32_t)p[t * 4 + 1] << 16) |
               ((uint32_t)p[t * 4 + 2] << 8) | (uint32_t)p[t * 4 + 3];
    }
    for (int t = 16; t < 80; ++t) {
        w[t] = rol32(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int t = 0; t < 80; ++t) {
        uint32_t f = 0, k = 0;
        if (t < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999u;
        } else if (t < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (t < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        const uint32_t tmp = rol32(a, 5) + f + e + k + w[t];
        e = d;
        d = c;
        c = rol32(b, 30);
        b = a;
        a = tmp;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

// SHA-1 摘要（20 字节）。仓库里没有现成实现（sqlite3 自带的那份不外露），故自带最小版。
void sha1(const uint8_t* data, size_t n, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    const uint64_t totalBits = (uint64_t)n * 8;
    size_t off = 0;
    for (; off + 64 <= n; off += 64) sha1Block(data + off, h);
    uint8_t tail[128];
    const size_t rem = n - off;
    if (rem) std::memcpy(tail, data + off, rem);
    const size_t used = rem + 1;
    tail[used - 1] = 0x80;
    const size_t total = (used <= 56) ? 64 : 128;
    std::memset(tail + used, 0, total - used - 8);
    for (int k = 0; k < 8; ++k) tail[total - 1 - k] = (uint8_t)(totalBits >> (8 * k));
    sha1Block(tail, h);
    if (total == 128) sha1Block(tail + 64, h);
    for (int k = 0; k < 5; ++k) {
        out[k * 4] = (uint8_t)(h[k] >> 24);
        out[k * 4 + 1] = (uint8_t)(h[k] >> 16);
        out[k * 4 + 2] = (uint8_t)(h[k] >> 8);
        out[k * 4 + 3] = (uint8_t)h[k];
    }
}

// base64 编码（含 '=' 补位）
std::string base64Encode(const uint8_t* data, size_t n) {
    static const char* tbl =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((n + 2) / 3) * 4);
    size_t i = 0;
    for (; i + 3 <= n; i += 3) {
        const uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | data[i + 2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back(tbl[v & 63]);
    }
    const size_t rem = n - i;
    if (rem == 1) {
        const uint32_t v = (uint32_t)data[i] << 16;
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out += "==";
    } else if (rem == 2) {
        const uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8);
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

// 全小写
std::string toLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// 去首尾空白（空格/tab）
std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) --e;
    return s.substr(b, e - b);
}

// 拆行（兼容 \r\n 与 \n；空行丢弃）
std::vector<std::string> splitLines(const std::string& block) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : block) {
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            if (!cur.empty()) lines.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty() && cur.back() == '\r') cur.pop_back();
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

// 解析请求行：METHOD TARGET HTTP/x.y
bool parseRequestLine(const std::string& line, HandshakeRequest& out, std::string& err) {
    const size_t sp1 = line.find(' ');
    if (sp1 == std::string::npos) {
        err = "malformed request line";
        return false;
    }
    const size_t sp2 = line.find(' ', sp1 + 1);
    out.method = line.substr(0, sp1);
    const std::string target = (sp2 == std::string::npos)
                                   ? line.substr(sp1 + 1)
                                   : line.substr(sp1 + 1, sp2 - sp1 - 1);
    const size_t q = target.find('?');
    if (q == std::string::npos) {
        out.path = target;
        out.query.clear();
    } else {
        out.path = target.substr(0, q);
        out.query = target.substr(q + 1);
    }
    return true;
}

// 解析一行头（大小写不敏感地找 Sec-WebSocket-Key / -Version / Origin）
void parseHeaderLine(const std::string& line, HandshakeRequest& out) {
    const size_t colon = line.find(':');
    if (colon == std::string::npos) return;
    const std::string name = toLower(trim(line.substr(0, colon)));
    const std::string value = trim(line.substr(colon + 1));
    if (name == "sec-websocket-key") out.secWebSocketKey = value;
    else if (name == "sec-websocket-version") out.secWebSocketVersion = value;
    else if (name == "origin") out.origin = value;
}

}  // namespace

std::string computeAcceptKey(const std::string& secWebSocketKey) {
    const std::string input = secWebSocketKey + kWsGuid;
    uint8_t digest[20];
    sha1((const uint8_t*)input.data(), input.size(), digest);
    return base64Encode(digest, sizeof(digest));
}

bool isWebSocketUpgrade(const std::string& headerBlock) {
    for (const auto& line : splitLines(headerBlock)) {
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        if (toLower(trim(line.substr(0, colon))) != "upgrade") continue;
        if (toLower(trim(line.substr(colon + 1))) == "websocket") return true;
    }
    return false;
}

bool parseHandshakeRequest(const std::string& headerBlock, HandshakeRequest& out, std::string& err) {
    out = HandshakeRequest();
    err.clear();
    const std::vector<std::string> lines = splitLines(headerBlock);
    if (lines.empty()) {
        err = "empty handshake request";
        return false;
    }
    if (!parseRequestLine(lines[0], out, err)) return false;
    for (size_t i = 1; i < lines.size(); ++i) parseHeaderLine(lines[i], out);
    if (out.secWebSocketKey.empty()) {
        err = "missing Sec-WebSocket-Key";
        return false;
    }
    return true;
}

std::string buildHandshakeResponse(const std::string& acceptKey) {    std::string out;
    out.reserve(256);
    out += "HTTP/1.1 101 Switching Protocols\r\n";
    out += "Upgrade: websocket\r\n";
    out += "Connection: Upgrade\r\n";
    out += "Sec-WebSocket-Accept: ";
    out += acceptKey;
    out += "\r\n\r\n";
    return out;
}

}  // namespace ws
}  // namespace midware
