// http_static_test —— 本地事件服务器「静态文件端点 /static」的独立验证（2026-11-01）。
// 覆盖：纯函数（%XX 解码 / MIME 表 / 请求行解析）+ 真 socket 端到端（401/400/403/404/200/HEAD）。
#include "http_events_platform.h"

#include "http_events.h"
#include "http_events_static.h"

#include "utils/support/path_util.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <string>
#include <thread>

namespace fs = std::filesystem;

// midware::Log / WriteErrorLog 的测试桩（真实现拉 midware_util，本测试不引 CEF 依赖链）。
namespace midware {

// 吞掉日志：测试只关心 HTTP 响应本身。
void Log(const char*, ...) {}

// 吞掉错误日志：同上。
void WriteErrorLog(const char*, ...) {}

// JsonGet 桩：与 src/midware/_util/midware_util.cpp 的真实现同口径（WS 通道取 sid 用）。
std::string JsonGet(const std::string& j, const std::string& key) {
    const std::string k = "\"" + key + "\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return "";
    p += k.size();
    while (p < j.size() && (j[p] == ':' || j[p] == ' ')) p++;
    if (p >= j.size()) return "";
    if (j[p] == '"') {
        p++;
        std::string r;
        while (p < j.size() && j[p] != '"') {
            if (j[p] == '\\' && p + 1 < j.size()) {
                p++;
                const char c = j[p];
                if (c == 'n') r += '\n';
                else if (c == 't') r += '\t';
                else if (c == 'r') r += '\r';
                else r += c;
            } else {
                r += j[p];
            }
            p++;
        }
        return r;
    }
    std::string r;
    while (p < j.size() && j[p] != ',' && j[p] != '}' && j[p] != ' ' && j[p] != ':') {
        r += j[p];
        p++;
    }
    return r;
}

}  // namespace midware

namespace {

int g_pass = 0;
int g_fail = 0;

// 中文目录名的 UTF-8 字节（"中文目录"）—— 用来验证 Windows 窄字符路径不乱码。
const char* kZhDir = "\xE4\xB8\xAD\xE6\x96\x87\xE7\x9B\xAE\xE5\xBD\x95";

// 记一条断言结果。
void check(const char* name, bool cond, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
        std::printf("  PASS  %s\n", name);
    } else {
        ++g_fail;
        std::printf("  FAIL  %s%s%s\n", name, detail.empty() ? "" : " - ", detail.c_str());
    }
}

// %XX 解码：UTF-8 还原、'+' 不当空格、非法转义原样保留。
void testUrlDecode() {
    using midware::httpstatic::urlDecode;
    check("decode utf8", urlDecode("%E4%B8%AD%E6%96%87") == "\xE4\xB8\xAD\xE6\x96\x87");
    check("decode plain", urlDecode("abc") == "abc");
    check("decode keep plus", urlDecode("a+b") == "a+b");
    check("decode bad escape", urlDecode("%zz") == "%zz");
    check("decode trailing pct", urlDecode("100%") == "100%");
    check("decode win path", urlDecode("D%3A%5Ctmp%5Ca.html") == "D:\\tmp\\a.html");
}

// MIME 表：文本类带 charset；大写扩展名同样命中；未知类型回退 octet-stream。
void testMime() {
    using midware::httpstatic::mimeTypeFor;
    check("mime html", mimeTypeFor("a.html") == "text/html; charset=utf-8", mimeTypeFor("a.html"));
    check("mime png", mimeTypeFor("a.png") == "image/png", mimeTypeFor("a.png"));
    check("mime upper ext", mimeTypeFor("A.PDF") == "application/pdf", mimeTypeFor("A.PDF"));
    check("mime wasm", mimeTypeFor("a.wasm") == "application/wasm", mimeTypeFor("a.wasm"));
    check("mime unknown", mimeTypeFor("a.bin") == "application/octet-stream", mimeTypeFor("a.bin"));
    check("mime no ext", mimeTypeFor("noext") == "application/octet-stream", mimeTypeFor("noext"));
    check("mime dotted name", mimeTypeFor("a.b.css") == "text/css; charset=utf-8");
}

// 请求行解析：只认 /static；非 /static 交回主路由。
void testParse() {
    using midware::httpstatic::parseStaticRequest;
    using midware::httpstatic::StaticRequest;
    StaticRequest r;
    const bool ok = parseStaticRequest("GET /static?path=a&token=b HTTP/1.1\r\nHost: x\r\n\r\n", r);
    check("parse get", ok && r.method == "GET" && r.query == "path=a&token=b", r.query);
    const bool ok2 = parseStaticRequest("HEAD /static HTTP/1.1\r\n\r\n", r);
    check("parse head no query", ok2 && r.method == "HEAD" && r.query.empty());
    check("parse other path", !parseStaticRequest("GET /ws HTTP/1.1\r\n\r\n", r));
    check("parse malformed", !parseStaticRequest("GARBAGE\r\n\r\n", r));
}

// percent 编码（只留 unreserved 字符）—— 与前端 encodeURIComponent 同口径。
std::string urlEncode(const std::string& s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char ch : s) {
        const bool plain = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                           (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
                           ch == '.' || ch == '~';
        if (plain) {
            out.push_back((char)ch);
        } else {
            out.push_back('%');
            out.push_back(kHex[ch >> 4]);
            out.push_back(kHex[ch & 0x0F]);
        }
    }
    return out;
}

// fs::path → UTF-8 字符串（Windows native path 是 UTF-16，必须转回 UTF-8 才能拼 URL）。
std::string toUtf8(const fs::path& p) {
    return std::string(reinterpret_cast<const char*>(p.u8string().c_str()));
}

// 响应是否已收全（头 + Content-Length 字节的 body）。
bool responseComplete(const std::string& resp) {
    const size_t head_end = resp.find("\r\n\r\n");
    if (head_end == std::string::npos) return false;
    const size_t cl = resp.find("Content-Length: ");
    if (cl == std::string::npos) return true;
    const size_t val = resp.find_first_of("\r\n", cl);
    if (val == std::string::npos) return false;
    const long long len = atoll(resp.substr(cl + 16, val - cl - 16).c_str());
    return (long long)resp.size() >= (long long)(head_end + 4 + len);
}

#ifdef _WIN32
using TestSock = SOCKET;
constexpr TestSock kBadSock = INVALID_SOCKET;
#else
using TestSock = int;
constexpr TestSock kBadSock = -1;
#endif

// 关一个测试用 socket。
void closeSock(TestSock s) {
#ifdef _WIN32
    if (s != INVALID_SOCKET) ::closesocket(s);
#else
    if (s >= 0) ::close(s);
#endif
}

// 发一条原始 HTTP 请求并读回完整响应（读到 Content-Length 收全或对端关闭为止）。
std::string httpRoundTrip(int port, const std::string& request) {
    TestSock s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == kBadSock) return "";
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(s, (sockaddr*)&addr, sizeof(addr)) != 0) {
        closeSock(s);
        return "";
    }
#ifdef _WIN32
    ::send(s, request.data(), (int)request.size(), 0);
#else
    ::send(s, request.data(), request.size(), 0);
#endif
    std::string resp;
    char buf[4096];
    while (!responseComplete(resp)) {
#ifdef _WIN32
        const int n = ::recv(s, buf, (int)sizeof(buf), 0);
#else
        const ssize_t n = ::recv(s, buf, sizeof(buf), 0);
#endif
        if (n <= 0) break;
        resp.append(buf, (size_t)n);
    }
    closeSock(s);
    return resp;
}

// 拼一条 GET 请求。
std::string getReq(int port, const std::string& target) {
    return "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n\r\n";
}

// 建测试夹具：page.html / pic.png / sub 目录 / 中文名目录。
fs::path makeFixture() {
    const fs::path dir = fs::temp_directory_path() / "memoc_http_static_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "sub", ec);
    fs::create_directories(dir / memoc::util::utf8Path(kZhDir), ec);
    std::ofstream(dir / "page.html", std::ios::binary) << "<html>ok \xE4\xB8\xAD\xE6\x96\x87</html>";
    std::ofstream(dir / "pic.png", std::ios::binary) << "\x89PNG";
    std::ofstream(dir / memoc::util::utf8Path(kZhDir) / "zh.txt", std::ios::binary) << "zh";
    return dir;
}

// 200 分支：正常文件 → 状态码 / Content-Type / Content-Length / body 齐全。
void testE2EOk(int port, const std::string& token, const fs::path& dir) {
    const fs::path page = dir / "page.html";
    const std::string target = "/static?path=" + urlEncode(toUtf8(page)) + "&token=" + token;
    const std::string resp = httpRoundTrip(port, getReq(port, target));
    check("e2e status 200", resp.rfind("HTTP/1.1 200", 0) == 0, resp.substr(0, 32));
    check("e2e content-type", resp.find("Content-Type: text/html; charset=utf-8") != std::string::npos);
    check("e2e content-length",
          resp.find("Content-Length: " + std::to_string(fs::file_size(page))) != std::string::npos);
    check("e2e body", resp.find("<html>ok \xE4\xB8\xAD\xE6\x96\x87</html>") != std::string::npos);
}

// 401/400 分支：令牌缺失或不符 ⇒ 401；path 缺失或非绝对路径 ⇒ 400。
void testE2EAuth(int port, const std::string& token, const fs::path& dir) {
    const std::string enc = urlEncode(toUtf8(dir / "page.html"));
    const std::string no_tok = httpRoundTrip(port, getReq(port, "/static?path=" + enc));
    check("e2e 401 no token", no_tok.rfind("HTTP/1.1 401", 0) == 0, no_tok.substr(0, 32));
    const std::string bad_tok =
        httpRoundTrip(port, getReq(port, "/static?path=" + enc + "&token=deadbeef"));
    check("e2e 401 bad token", bad_tok.rfind("HTTP/1.1 401", 0) == 0, bad_tok.substr(0, 32));
    const std::string no_path = httpRoundTrip(port, getReq(port, "/static?token=" + token));
    check("e2e 400 no path", no_path.rfind("HTTP/1.1 400", 0) == 0, no_path.substr(0, 32));
    const std::string rel = httpRoundTrip(port, getReq(port, "/static?path=page.html&token=" + token));
    check("e2e 400 relative", rel.rfind("HTTP/1.1 400", 0) == 0, rel.substr(0, 32));
}

// 404/403 分支：文件不存在 ⇒ 404；目录 ⇒ 403（且不列目录内容）。
void testE2EMissing(int port, const std::string& token, const fs::path& dir) {
    const std::string enc = urlEncode(toUtf8(dir / "nope.html"));
    const std::string nf = httpRoundTrip(port, getReq(port, "/static?path=" + enc + "&token=" + token));
    check("e2e 404 missing", nf.rfind("HTTP/1.1 404", 0) == 0, nf.substr(0, 32));
    const std::string enc_dir = urlEncode(toUtf8(dir / "sub"));
    const std::string forbidden =
        httpRoundTrip(port, getReq(port, "/static?path=" + enc_dir + "&token=" + token));
    check("e2e 403 directory", forbidden.rfind("HTTP/1.1 403", 0) == 0, forbidden.substr(0, 32));
    check("e2e 403 no listing", forbidden.find("page.html") == std::string::npos);
}

// HEAD 分支：只回头（Content-Length 照填），不送 body。
void testE2EHead(int port, const std::string& token, const fs::path& dir) {
    const fs::path page = dir / "page.html";
    const std::string target = "/static?path=" + urlEncode(toUtf8(page)) + "&token=" + token;
    const std::string req = "HEAD " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    const std::string resp = httpRoundTrip(port, req);
    check("e2e head 200", resp.rfind("HTTP/1.1 200", 0) == 0, resp.substr(0, 32));
    check("e2e head length",
          resp.find("Content-Length: " + std::to_string(fs::file_size(page))) != std::string::npos);
    check("e2e head no body", resp.find("<html>") == std::string::npos);
}

// 中文路径：目录名含中文时仍能命中（Windows 窄字符按 ANSI 解码 ⇒ 必须走 UTF-16）。
void testE2EChinese(int port, const std::string& token, const fs::path& dir) {
    const fs::path file = dir / memoc::util::utf8Path(kZhDir) / "zh.txt";
    const std::string target = "/static?path=" + urlEncode(toUtf8(file)) + "&token=" + token;
    const std::string resp = httpRoundTrip(port, getReq(port, target));
    check("e2e chinese path 200", resp.rfind("HTTP/1.1 200", 0) == 0, resp.substr(0, 32));
    check("e2e chinese body", resp.find("\r\n\r\nzh") != std::string::npos, resp);
}

// 路由分支：非 /static 且非 WS 升级 ⇒ 400（静态分支没误吞请求）。
void testE2ERouting(int port) {
    const std::string resp = httpRoundTrip(port, getReq(port, "/other"));
    check("e2e 400 unknown path", resp.rfind("HTTP/1.1 400", 0) == 0, resp.substr(0, 32));
}

// 连上就关、什么也不发 ⇒ 服务端读头失败（handleConnection 的第一条早退分支）。
void connectAndClose(int port) {
    TestSock s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == kBadSock) return;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(s, (sockaddr*)&addr, sizeof(addr)) == 0) closeSock(s);
}

// 等连接表归零（连接处理线程是异步的 ⇒ 轮询等它收尾）。
bool waitConnCountZero(int timeoutMs) {
    auto& srv = midware::HttpEventsServer::instance();
    for (int waited = 0; waited <= timeoutMs; waited += 20) {
        if (srv.connCount() == 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return srv.connCount() == 0;
}

// 连接表回收：连接结束（正常静态 / 坏请求 / 头读失败）后必须从 conns_ 里摘掉。
// 🔴 早前 handleConnection 的三条早退分支只 closeConn 不摘表
//    ⇒ 每个请求都在 conns_ 里留下一个僵尸 Conn（连接表泄漏）。
void testConnTableDrained(int port) {
    check("连接表/前面的用例结束后 conns_ 归零", waitConnCountZero(5000),
          "connCount=" + std::to_string(midware::HttpEventsServer::instance().connCount()));
    for (int i = 0; i < 8; ++i) httpRoundTrip(port, getReq(port, "/other"));
    for (int i = 0; i < 8; ++i) httpRoundTrip(port, getReq(port, "/static?path=nope"));
    for (int i = 0; i < 8; ++i) connectAndClose(port);
    check("连接表/坏请求与头读失败后 conns_ 归零", waitConnCountZero(5000),
          "connCount=" + std::to_string(midware::HttpEventsServer::instance().connCount()));
}

}  // namespace

int main() {
    testUrlDecode();
    testMime();
    testParse();

    auto& srv = midware::HttpEventsServer::instance();
    if (!srv.start("127.0.0.1:0")) {
        std::printf("FAIL  server start failed\n");
        return 1;
    }
    const int port = srv.boundPort();
    const std::string token = srv.wsToken();
    const fs::path dir = makeFixture();
    testE2EOk(port, token, dir);
    testE2EAuth(port, token, dir);
    testE2EMissing(port, token, dir);
    testE2EHead(port, token, dir);
    testE2EChinese(port, token, dir);
    testE2ERouting(port);
    testConnTableDrained(port);
    srv.stop();
    std::printf("----\nPASS %d  FAIL %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
