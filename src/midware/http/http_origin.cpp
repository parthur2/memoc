// http_origin.cpp —— Origin 白名单 / 握手令牌 / query 取参的实现（WS 通道口径）
#include "http_origin.h"

#include <cctype>
#include <random>

namespace midware {

namespace {

// 全小写
std::string toLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

} // namespace

bool originAllowed(const std::string& origin, int ownPort) {
    if (origin.empty()) return true;
    const std::string ol = toLower(origin);
    if (ol == "null") return true;
    if (ol == "file://") return true;
    const std::string p127 = "http://127.0.0.1:" + std::to_string(ownPort);
    const std::string ploc = "http://localhost:" + std::to_string(ownPort);
    return ol == p127 || ol == ploc;
}

std::string makeHandshakeToken() {
    static const char* kHex = "0123456789abcdef";
    std::random_device rd;
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 32; ++i) out.push_back(kHex[rd() & 0x0F]);
    return out;
}

bool queryParam(const std::string& query, const std::string& key, std::string& out) {
    size_t i = 0;
    while (i < query.size()) {
        size_t amp = query.find('&', i);
        if (amp == std::string::npos) amp = query.size();
        const std::string kv = query.substr(i, amp - i);
        const size_t eq = kv.find('=');
        const std::string k = (eq == std::string::npos) ? kv : kv.substr(0, eq);
        if (k == key) {
            out = (eq == std::string::npos) ? std::string() : kv.substr(eq + 1);
            return true;
        }
        i = amp + 1;
    }
    return false;
}

} // namespace midware
