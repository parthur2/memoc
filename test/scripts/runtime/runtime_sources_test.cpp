// runtime_sources_test.cpp —— 多版本源：语言 → 源优先级、逐源合并去重、GitHub 限流原因码。
// 被测对象 = src/midware/runtime/runtime_sources.* + runtime_versions.cpp（单源解析）。
#include "../../../src/midware/runtime/runtime_sources.h"
#include "../../../src/midware/runtime/runtime_versions.h"
#include "../../../src/utils/support/http_transport.h"
#include "runtime_test_shared.h"

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using memoc_test::g_fail;
using memoc_test::g_pass;
using midware::runtime::EffSource;
using midware::runtime::LangDef;
using midware::runtime::SourceFetch;
using midware::runtime::VersionSource;

/// 断言一条；失败会把名字打出来（与其它 runtime 场景同一套计数）。
void check(bool ok, const std::string& name) {
    if (ok) {
        g_pass += 1;
        std::printf("[PASS] %s\n", name.c_str());
    } else {
        g_fail += 1;
        std::printf("[FAIL] %s\n", name.c_str());
    }
}

/// 一个按路径回固定内容的 HTTP 服务（回 403 + 限流正文也能测）。
class StubServer {
public:
    ~StubServer() { stop(); }

    /// 起服务；返回端口（0 = 失败）。
    int start() {
        listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd_ == agent::http::detail::kInvalidSocket) return 0;
        int one = 1;
        ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR,
                     reinterpret_cast<const char*>(&one), sizeof(one));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return 0;
        if (::listen(listenFd_, 8) != 0) return 0;
        socklen_t len = sizeof(addr);
        if (::getsockname(listenFd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return 0;
        port_ = ::ntohs(addr.sin_port);
        running_ = true;
        worker_ = std::thread([this] { loop(); });
        return port_;
    }

    /// 停服务并回收线程。
    void stop() {
        running_ = false;
        if (listenFd_ != agent::http::detail::kInvalidSocket) {
            ::closesocket(listenFd_);
            listenFd_ = agent::http::detail::kInvalidSocket;
        }
        if (worker_.joinable()) worker_.join();
    }

    std::string base() const { return "http://127.0.0.1:" + std::to_string(port_); }

    /// 登记一条路由（路径 → 正文 + 状态码）。
    void route(const std::string& path, const std::string& body, int status = 200) {
        std::lock_guard<std::mutex> g(mu_);
        routes_[path] = {body, status};
    }

private:
    struct Route {
        std::string body;
        int status = 200;
    };

    /// 收一个请求：读请求头 → 按路径回内容（没登记的路径回 404）。
    void handle(agent::http::detail::Socket client) {
        std::string req;
        char buf[2048];
        for (int i = 0; i < 16; i += 1) {
            const int n = ::recv(client, buf, sizeof(buf), 0);
            if (n <= 0) break;
            req.append(buf, static_cast<size_t>(n));
            if (req.find("\r\n\r\n") != std::string::npos) break;
        }
        const std::string path = pathOf(req);
        Route r;
        {
            std::lock_guard<std::mutex> g(mu_);
            const auto it = routes_.find(path);
            if (it != routes_.end()) r = it->second;
        }
        if (r.body.empty()) {
            respond(client, 404, "not found");
            return;
        }
        respond(client, r.status, r.body);
    }

    /// 从请求首行里取路径（"GET /cn/ HTTP/1.1" ⇒ "/cn/"）。
    static std::string pathOf(const std::string& req) {
        const size_t sp = req.find(' ');
        if (sp == std::string::npos) return "/";
        const size_t sp2 = req.find(' ', sp + 1);
        if (sp2 == std::string::npos) return req.substr(sp + 1);
        return req.substr(sp + 1, sp2 - sp - 1);
    }

    /// 回一个完整的 HTTP 响应（Connection: close ⇒ 客户端读完就断）。
    static void respond(agent::http::detail::Socket client, int status, const std::string& body) {
        const std::string head = "HTTP/1.1 " + std::to_string(status) + " X\r\n"
                                 "Content-Type: text/html; charset=utf-8\r\n"
                                 "Content-Length: " + std::to_string(body.size()) + "\r\n"
                                 "Connection: close\r\n\r\n";
        const std::string out = head + body;
        ::send(client, out.data(), static_cast<int>(out.size()), 0);
    }

    void loop() {
        while (running_) {
            const agent::http::detail::Socket client = ::accept(listenFd_, nullptr, nullptr);
            if (client == agent::http::detail::kInvalidSocket) break;
            handle(client);
            ::closesocket(client);
        }
    }

    agent::http::detail::Socket listenFd_ = agent::http::detail::kInvalidSocket;
    int port_ = 0;
    std::atomic<bool> running_{false};
    std::thread worker_;
    std::mutex mu_;
    std::map<std::string, Route> routes_;
    agent::http::detail::WsaGuard wsa_;
};

/// 一个「根目录 → 版本目录 → 资产文件」两层目录源（html_packages）。
LangDef makeDemoDef(const std::string& base) {
    LangDef def;
    def.id = "demo";
    def.limit = 10;
    def.versionsFormat = "html_packages";
    def.versionPattern = "([0-9]+[.][0-9]+[.][0-9]+)";
    def.versionDirPattern = "v([0-9]+[.][0-9]+[.][0-9]+)";
    def.assetPattern = "pkg-.*\\.zip$";
    def.versionsUrl = base + "/origin/";
    def.assetUrlMirror = base + "/origin/{tag}/{name}";
    VersionSource cn;
    cn.id = "cn";
    cn.url = base + "/cn/";
    cn.format = "html_packages";
    cn.assetMirror = base + "/cn/{tag}/{name}";
    def.versionSources.push_back(cn);
    return def;
}

/// 场景 S1：源顺序由优先级表决定（中文 ⇒ cn 优先；英文 ⇒ origin 优先）。
void scenarioSourceOrder(const LangDef& def) {
    const std::vector<EffSource> zh = midware::runtime::orderedSources(def, {"cn", "origin"});
    check(zh.size() == 2, "两个源都在候选里");
    check(!zh.empty() && zh[0].id == "cn", "中文优先级 ⇒ 第一个源是 cn（国内镜像）");
    check(zh.size() > 1 && zh[1].id == "origin", "第二个源是语言级原址源");
    const std::vector<EffSource> en = midware::runtime::orderedSources(def, {"origin", "cn"});
    check(!en.empty() && en[0].id == "origin", "英文优先级 ⇒ 第一个源是 origin（GitHub 原址）");
    const std::vector<EffSource> none = midware::runtime::orderedSources(def, {});
    check(!none.empty() && none[0].id == "cn", "没配优先级 ⇒ 按 catalog 声明顺序");
}

/// 场景 S2：逐源取版本并合并去重（版本号去重；先到的源决定资产地址；结果按版本降序）。
void scenarioMergeAcrossSources(const LangDef& def) {
    const SourceFetch zh = midware::runtime::fetchMerged(def, {"cn", "origin"});
    check(zh.code.empty(), "两源都成功 ⇒ 没有失败原因");
    check(zh.versions.size() == 3, "两源合并去重后共 3 个版本");
    if (zh.versions.size() < 3) return;
    check(zh.versions[0].version == "3.0.0", "合并后按版本号降序");
    check(zh.versions[1].version == "2.0.0", "cn 源的版本排在中间");
    check(zh.versions[2].version == "1.0.0", "两源都有的版本去重后只留一条");
    check(zh.versions[2].url.find("/cn/") != std::string::npos,
          "重复版本的资产地址取先到的源（cn）");
    check(zh.versions[0].url.find("/origin/") != std::string::npos,
          "cn 源没有的版本用后一个源的地址");
}

/// 场景 S3：GitHub 未认证限流（403 + rate limit 正文）⇒ 原因码可读。
void scenarioRateLimit(const std::string& base) {
    LangDef def;
    def.id = "gh";
    def.limit = 5;
    def.versionsUrl = base + "/gh.json";
    def.versionsFormat = "json_array";
    def.versionField = "version";
    EffSource src;
    src.id = "origin";
    src.url = def.versionsUrl;
    src.format = def.versionsFormat;
    const SourceFetch res = midware::runtime::fetchSourceVersions(def, src);
    check(res.versions.empty(), "限流时没有版本");
    check(res.code == "github_rate_limit", "403 + rate limit 正文 ⇒ 原因码 github_rate_limit");
    check(res.message.find("GitHub") != std::string::npos, "原因文案点名 GitHub");
}

/// 场景 S4：全部源都失败 ⇒ 回原因码，且不产出任何版本（上层据此保留旧缓存）。
void scenarioAllSourcesFail(const std::string& base) {
    LangDef def;
    def.id = "dead";
    def.limit = 5;
    def.versionsUrl = base + "/missing.json";
    def.versionsFormat = "json_array";
    def.versionField = "version";
    const SourceFetch res = midware::runtime::fetchMerged(def, {"cn", "origin"});
    check(res.versions.empty(), "全部源失败 ⇒ 没有版本");
    check(!res.code.empty(), "全部源失败 ⇒ 带回原因码");
    check(!res.message.empty(), "全部源失败 ⇒ 带回可读原因");
}

/// 场景 S5：目录名带百分号编码（镜像站常见 "LLVM%2023.1.4"）⇒ 解码后再匹配版本目录正则。
void scenarioEncodedDirName(const std::string& base) {
    LangDef def;
    def.id = "enc";
    def.limit = 5;
    def.versionsFormat = "html_packages";
    def.versionPattern = "([0-9]+[.][0-9]+[.][0-9]+)";
    def.versionDirPattern = "LLVM[- ]([0-9]+[.][0-9]+[.][0-9]+)";
    def.assetPattern = "clang\\+llvm-.*\\.tar\\.zst$";
    EffSource src;
    src.id = "cn";
    src.url = base + "/enc/";
    src.format = "html_packages";
    const SourceFetch res = midware::runtime::fetchSourceVersions(def, src);
    check(res.versions.size() == 1, "编码目录名也能解析出版本");
    if (res.versions.empty()) return;
    check(res.versions[0].version == "23.1.4", "版本号从解码后的目录名里取");
    check(res.versions[0].url.find("clang+llvm-23.1.4") != std::string::npos,
          "资产地址指向编码目录下的文件");
}

/// 场景 S6：锚文本带标签（SourceForge 的目录项是 <a><svg/><span>名字</span></a>）⇒ 仍要解析出版本。
/// 🔴 锚点还**跨行**（`<a …>` 与 `</a>` 不在同一行）⇒ 正则的 `.` 必须能吃换行，否则整条锚丢掉。
void scenarioNestedAnchorTags(const std::string& base) {
    LangDef def;
    def.id = "sf";
    def.limit = 5;
    def.versionsFormat = "html_packages";
    def.versionPattern = "([0-9]+[.][0-9]+[.][0-9]+)";
    def.versionDirPattern = "v([0-9]+[.][0-9]+[.][0-9]+)";
    def.assetPattern = "pkg-.*\\.zip$";
    EffSource src;
    src.id = "cn";
    src.url = base + "/sf/";
    src.format = "html_packages";
    src.assetMirror = base + "/sf/{tag}/{name}";
    const SourceFetch res = midware::runtime::fetchSourceVersions(def, src);
    check(res.versions.size() == 1, "锚文本带标签时也能解析出版本");
    if (res.versions.empty()) return;
    check(res.versions[0].version == "1.0.0", "版本号取自解码后的资产名");
    check(res.versions[0].url.find("pkg-1.0.0.zip") != std::string::npos, "资产地址用资产镜像模板拼");
}

/// 场景 S7：同一版本号对应多个目录（不同编译套件）⇒ 第一个目录没有目标资产时，后面的目录胜出。
void scenarioMultiDirPerVersion(const std::string& base) {
    LangDef def;
    def.id = "multi";
    def.limit = 5;
    def.versionsFormat = "html_packages";
    def.versionPattern = "([0-9]+[.][0-9]+[.][0-9]+)";
    def.versionDirPattern = "v([0-9]+[.][0-9]+[.][0-9]+)";
    def.assetPattern = "pkg-ucrt-.*\\.zip$";
    EffSource src;
    src.id = "cn";
    src.url = base + "/multi/";
    src.format = "html_packages";
    src.assetMirror = base + "/multi/{tag}/{name}";
    const SourceFetch res = midware::runtime::fetchSourceVersions(def, src);
    check(res.versions.size() == 1, "同版本号的第二个目录有资产时仍能取到版本");
    if (res.versions.empty()) return;
    check(res.versions[0].version == "1.0.0", "版本号取自资产名");
    check(res.versions[0].tag == "v1.0.0-ucrt", "用的是有资产的目录（不是第一个目录）");
}

}  // namespace

void runSourceScenarios() {
    StubServer srv;
    const int port = srv.start();
    check(port > 0, "内容服务器起来了");
    if (port <= 0) return;
    const std::string base = srv.base();
    srv.route("/cn/", "<a href=\"/cn/v1.0.0/\">v1.0.0/</a><a href=\"/cn/v2.0.0/\">v2.0.0/</a>");
    srv.route("/cn/v1.0.0/", "<a href=\"/cn/v1.0.0/pkg-1.0.0.zip\">pkg-1.0.0.zip</a>");
    srv.route("/cn/v2.0.0/", "<a href=\"/cn/v2.0.0/pkg-2.0.0.zip\">pkg-2.0.0.zip</a>");
    srv.route("/origin/", "<a href=\"/origin/v1.0.0/\">v1.0.0/</a><a href=\"/origin/v3.0.0/\">v3.0.0/</a>");
    srv.route("/origin/v1.0.0/", "<a href=\"/origin/v1.0.0/pkg-1.0.0.zip\">pkg-1.0.0.zip</a>");
    srv.route("/origin/v3.0.0/", "<a href=\"/origin/v3.0.0/pkg-3.0.0.zip\">pkg-3.0.0.zip</a>");
    srv.route("/gh.json", "{\"message\":\"API rate limit exceeded for 112.123.14.31\"}", 403);
    srv.route("/enc/", "<a href=\"/enc/LLVM%2023.1.4/\">LLVM 23.1.4/</a>");
    srv.route("/enc/LLVM%2023.1.4/",
      "<a href=\"/enc/LLVM%2023.1.4/clang+llvm-23.1.4-x86_64-pc-windows-msvc.tar.zst\">clang+llvm</a>");
    srv.route("/sf/", "<a href=\"/sf/v1.0.0/\"\n   title=\"进入目录\">"
                      "<svg class=\"ico\"></svg><span class=\"name\">v1.0.0/</span></a>");
    srv.route("/sf/v1.0.0/", "<a href=\"/sf/v1.0.0/pkg-1.0.0.zip/download\"\n>"
                            "<span>pkg-1.0.0.zip</span></a>");
    srv.route("/multi/",
      "<a href=\"/multi/v1.0.0-msvcrt/\">v1.0.0-msvcrt/</a><a href=\"/multi/v1.0.0-ucrt/\">v1.0.0-ucrt/</a>");
    srv.route("/multi/v1.0.0-msvcrt/",
      "<a href=\"/multi/v1.0.0-msvcrt/pkg-msvcrt-1.0.0.zip\">pkg-msvcrt-1.0.0.zip</a>");
    srv.route("/multi/v1.0.0-ucrt/",
      "<a href=\"/multi/v1.0.0-ucrt/pkg-ucrt-1.0.0.zip\">pkg-ucrt-1.0.0.zip</a>");

    const LangDef def = makeDemoDef(base);
    scenarioSourceOrder(def);
    scenarioMergeAcrossSources(def);
    scenarioRateLimit(base);
    scenarioAllSourcesFail(base);
    scenarioEncodedDirName(base);
    scenarioNestedAnchorTags(base);
    scenarioMultiDirPerVersion(base);
    srv.stop();
}
