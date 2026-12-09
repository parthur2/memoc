// support/url_util.h —— URL 工具（纯字符串，header-only，无 socket 依赖）
// 提供：百分号编码/解码、URL 拆分、查询串拼接、内网地址字面量判定、LLM 端点路径去重。
#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace memoc::util {

/// 百分号编码（RFC 3986 unreserved 之外全部转义；UTF-8 按字节处理）。
/// 参数：s = 原始字符串。
inline std::string urlEncode(const std::string& s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                          c == '.' || c == '~';
        if (unreserved) {
            out += (char)c;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0x0F];
        }
    }
    return out;
}

/// 百分号解码（+ 不转空格，仅解 %XX；非法转义原样保留）。
/// 参数：s = 已编码字符串。
inline std::string urlDecode(const std::string& s) {
    std::string out;
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hexVal(s[i + 1]), lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

/// 拆分 URL：取 scheme / host / port / path(含 query)；host 为空时返回 false。
/// 参数：url = 完整 URL；scheme/host/port/path = 出参。
inline bool splitUrl(const std::string& url, std::string& scheme, std::string& host,
                     std::string& port, std::string& path) {
    std::string rest;
    scheme = "http";
    if (url.rfind("http://", 0) == 0) {
        rest = url.substr(7);
    } else if (url.rfind("https://", 0) == 0) {
        scheme = "https";
        rest = url.substr(8);
    } else {
        return false;
    }
    auto slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    path = slash == std::string::npos ? "/" : rest.substr(slash);
    auto at = authority.find('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);
    auto colon = authority.rfind(':');
    if (colon == std::string::npos) {
        host = authority;
        port = (scheme == "https") ? "443" : "80";
    } else {
        host = authority.substr(0, colon);
        port = authority.substr(colon + 1);
    }
    return !host.empty();
}

/// 判断 host 是否是 IP 字面量（IPv4 点分或 IPv6 冒号形式）。
/// 参数：host = 主机名（可能带方括号）。
inline bool hostIsIpLiteral(const std::string& host) {
    if (host.empty()) return false;
    if (host.find(':') != std::string::npos) return true;
    int dots = 0;
    for (char c : host) {
        if (c == '.') { ++dots; continue; }
        if (!std::isdigit((unsigned char)c)) return false;
    }
    return dots == 3;
}

/// 判断 IPv4 点分地址是否落在内网/保留段（SSRF 拦截用）。
/// 参数：ip = 点分十进制地址。
inline bool isPrivateIpv4(const std::string& ip) {
    unsigned int o[4] = {0, 0, 0, 0};
    size_t idx = 0, start = 0;
    for (size_t i = 0; i <= ip.size(); ++i) {
        if (i == ip.size() || ip[i] == '.') {
            if (idx >= 4) return false;
            std::string part = ip.substr(start, i - start);
            if (part.empty() || part.size() > 3) return false;
            unsigned int v = 0;
            for (char c : part) {
                if (!std::isdigit((unsigned char)c)) return false;
                v = v * 10 + (unsigned)(c - '0');
            }
            if (v > 255) return false;
            o[idx++] = v;
            start = i + 1;
        }
    }
    if (idx != 4) return false;
    if (o[0] == 10) return true;
    if (o[0] == 127) return true;
    if (o[0] == 0) return true;
    if (o[0] == 169 && o[1] == 254) return true;
    if (o[0] == 172 && o[1] >= 16 && o[1] <= 31) return true;
    if (o[0] == 192 && o[1] == 168) return true;
    if (o[0] == 100 && o[1] >= 64 && o[1] <= 127) return true;
    if (o[0] >= 224) return true;
    return false;
}

/// 判断 IPv6 字面量是否落在内网/保留段（含 ::1、fc00::/7、fe80::/10）。
/// 参数：ip = IPv6 字面量（可带方括号）。
inline bool isPrivateIpv6(const std::string& ip) {
    std::string s = ip;
    if (s.size() >= 2 && s.front() == '[' && s.back() == ']') s = s.substr(1, s.size() - 2);
    std::string low;
    for (char c : s) low += (char)std::tolower((unsigned char)c);
    if (low == "::1" || low == "::") return true;
    if (low.rfind("fe80", 0) == 0) return true;
    if (low.rfind("fc", 0) == 0 || low.rfind("fd", 0) == 0) return true;
    if (low.rfind("::ffff:127.", 0) == 0) return true;
    if (low.rfind("::ffff:10.", 0) == 0) return true;
    if (low.rfind("::ffff:192.168.", 0) == 0) return true;
    if (low.rfind("::ffff:172.", 0) == 0) return true;
    return false;
}

/// 判断一个 host 字面量是否是内网地址（IP 字面量才判；域名交给解析器判）。
/// 参数：host = 主机名。
inline bool hostIsPrivateLiteral(const std::string& host) {
    if (!hostIsIpLiteral(host)) return false;
    if (host.find(':') != std::string::npos) return isPrivateIpv6(host);
    return isPrivateIpv4(host);
}

/// 按 & 拆分查询串并解码成键值对(同名键保留最后一次)。
/// 参数：query = 不含前导 ? 的查询串。
inline std::vector<std::pair<std::string, std::string>> parseQuery(const std::string& query) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t pos = 0;
    while (pos <= query.size()) {
        size_t amp = query.find('&', pos);
        std::string kv = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        if (!kv.empty()) {
            size_t eq = kv.find('=');
            if (eq == std::string::npos) out.emplace_back(urlDecode(kv), std::string());
            else out.emplace_back(urlDecode(kv.substr(0, eq)), urlDecode(kv.substr(eq + 1)));
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return out;
}

/// 端点路径去重：base 末尾已有版本段（/v1、/v3）且 path 以同一段开头 ⇒ 去掉 path 里的这段。
/// 参数：base = 根地址；path = 端点路径。返回去重后的路径（不以 / 开头，由调用方拼）。
inline std::string dedupEndpointPath(const std::string& base, const std::string& path) {
    std::string p = path;
    if (p.empty()) return p;
    if (p.front() != '/') p = "/" + p;
    const size_t b = base.size();
    for (const char* seg : {"/v1", "/v3"}) {
        const std::string s(seg);
        const bool baseHas = b >= s.size() && base.compare(b - s.size(), s.size(), s) == 0;
        const bool pathHas = p.size() > s.size() && p.compare(0, s.size(), s) == 0 && p[s.size()] == '/';
        if (baseHas && pathHas) return p.substr(s.size());
    }
    return p;
}

/// LLM 聊天端点路径：默认端点行 ⇒ 拼在根地址后面的路径（空串 = 没配默认端点）。
/// ① 只认 chat/completions 端点：运行时只实现了 openai chat 协议，其它端点回退旧行为；
/// ② 版本段去重（老库里 path=/v1/chat/completions 配 base=…/v1 ⇒ 不拼成 /v1/v1/…）。
inline std::string llmChatEndpointPath(const std::string& default_path, const std::string& base) {
    if (default_path.empty()) return std::string();
    const std::string suffix = "/chat/completions";
    if (default_path.size() < suffix.size()
        || default_path.compare(default_path.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return std::string();
    }
    return dedupEndpointPath(base, default_path);
}

} // namespace memoc::util
