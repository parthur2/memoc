// builtin/web_search/web_guard.cpp —— fetch 目标的 SSRF 防护
#include "infra/tool/builtin/web_search/web_guard.h"

#include "../../../../../utils/support/url_util.h"

#include <cctype>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#endif

namespace agent::infra::builtin::web {

namespace {

/// Windows 下 WSAStartup/WSACleanup 的一次性守卫。
struct WsaInit {
    WsaInit() {
#ifdef _WIN32
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
#endif
    }
    ~WsaInit() {
#ifdef _WIN32
        WSACleanup();
#endif
    }
};

/// 把 IPv4/IPv6 文本地址判定为内网（IPv6 走简化判定）。
/// 参数：ip = 地址文本。
bool isPrivateAddress(const std::string& ip) {
    if (ip.find(':') != std::string::npos) return memoc::util::isPrivateIpv6(ip);
    return memoc::util::isPrivateIpv4(ip);
}

/// 主机名是否命中白名单（完全相等或其子域）。
/// 参数：host = 主机名（小写）；allow = 白名单（小写）。
bool hostAllowed(const std::string& host, const std::vector<std::string>& allow) {
    for (const auto& a : allow) {
        if (a.empty()) continue;
        if (host == a) return true;
        if (host.size() > a.size() &&
            host.compare(host.size() - a.size(), a.size(), a) == 0 &&
            host[host.size() - a.size() - 1] == '.') return true;
    }
    return false;
}

/// 字符串转小写。
/// 参数：s = 原串。
std::string lower(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out += (char)std::tolower((unsigned char)c);
    return out;
}

}  // namespace

bool hostResolvesToPrivate(const std::string& host, std::string* reason) {
    if (memoc::util::hostIsIpLiteral(host))
        return memoc::util::hostIsPrivateLiteral(host);
    WsaInit wsa;
    struct addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
        if (reason) *reason = "域名解析失败: " + host;
        freeaddrinfo(res);
        return true;
    }
    bool priv = false;
    std::string hit;
    for (struct addrinfo* p = res; p; p = p->ai_next) {
        char buf[INET6_ADDRSTRLEN] = {0};
        if (p->ai_family == AF_INET) {
            auto* a = (struct sockaddr_in*)p->ai_addr;
            if (!inet_ntop(AF_INET, &a->sin_addr, buf, sizeof(buf))) continue;
        } else if (p->ai_family == AF_INET6) {
            auto* a = (struct sockaddr_in6*)p->ai_addr;
            if (!inet_ntop(AF_INET6, &a->sin6_addr, buf, sizeof(buf))) continue;
        } else {
            continue;
        }
        if (isPrivateAddress(buf)) {
            priv = true;
            if (hit.empty()) hit = buf;
        }
    }
    freeaddrinfo(res);
    if (priv && reason) *reason = "目标解析到内网地址 " + hit + "（" + host + "）";
    return priv;
}

bool checkFetchUrl(const std::string& url, const std::vector<std::string>& allowHosts,
                   bool allowPrivate, std::string* err) {
    std::string scheme, host, port, path;
    if (!memoc::util::splitUrl(url, scheme, host, port, path)) {
        if (err) *err = "只允许 http/https 协议的 URL";
        return false;
    }
    if (!allowHosts.empty() && !hostAllowed(lower(host), allowHosts)) {
        if (err) *err = "域名不在 fetch 白名单内: " + host;
        return false;
    }
    if (allowPrivate) return true;
    std::string reason;
    if (hostResolvesToPrivate(host, &reason)) {
        if (err) *err = reason;
        return false;
    }
    return true;
}

}  // namespace agent::infra::builtin::web
