// utils/support/base64.cpp —— base64 编解码实现（表驱动，零依赖）。
#include "base64.h"

namespace memoc::util {
namespace {

const char kEnc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// 字符 → 6 位值的查表；-1 = 非法字符。
int decodeChar(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

}  // namespace

std::string base64Encode(const unsigned char* data, std::size_t n) {
    std::string out;
    if (!data || n == 0) return out;
    out.reserve(((n + 2) / 3) * 4);
    std::size_t i = 0;
    for (; i + 2 < n; i += 3) {
        const unsigned v = (static_cast<unsigned>(data[i]) << 16) |
                           (static_cast<unsigned>(data[i + 1]) << 8) |
                           static_cast<unsigned>(data[i + 2]);
        out += kEnc[(v >> 18) & 0x3F];
        out += kEnc[(v >> 12) & 0x3F];
        out += kEnc[(v >> 6) & 0x3F];
        out += kEnc[v & 0x3F];
    }
    const std::size_t rest = n - i;
    if (rest == 1) {
        const unsigned v = static_cast<unsigned>(data[i]) << 16;
        out += kEnc[(v >> 18) & 0x3F];
        out += kEnc[(v >> 12) & 0x3F];
        out += "==";
    } else if (rest == 2) {
        const unsigned v = (static_cast<unsigned>(data[i]) << 16) |
                           (static_cast<unsigned>(data[i + 1]) << 8);
        out += kEnc[(v >> 18) & 0x3F];
        out += kEnc[(v >> 12) & 0x3F];
        out += kEnc[(v >> 6) & 0x3F];
        out += '=';
    }
    return out;
}

std::string base64Encode(const std::string& raw) {
    return base64Encode(reinterpret_cast<const unsigned char*>(raw.data()), raw.size());
}

bool base64Decode(const std::string& text, std::string* out) {
    if (!out) return false;
    out->clear();
    int buf = 0;
    int bits = 0;
    for (char c : text) {
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
        if (c == '=') break;
        const int v = decodeChar(c);
        if (v < 0) return false;
        buf = (buf << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out->push_back(static_cast<char>((buf >> bits) & 0xFF));
        }
    }
    return true;
}

}  // namespace memoc::util
