// download_test.cpp —— 下载核心与管理模块自测（本地真起 HTTP 服务、真下载、真校验字节）
// 覆盖：单流下载 / 多线程分片 / 断点续传 / 暂停继续 / 中途断开 / download.db 落库与垃圾箱
#include "download/core/dl_task.h"
#include "download/manager/dl_db.h"
#include "download/manager/dl_manager.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using agent::download::core::Progress;
using agent::download::core::Task;
using agent::download::core::TaskRequest;
using agent::download::manager::DownloadManager;
using agent::download::manager::DownloadRow;

namespace {

int g_fail = 0;
int g_pass = 0;

void check(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
        std::printf("  [PASS] %s\n", what.c_str());
    } else {
        ++g_fail;
        std::printf("  [FAIL] %s\n", what.c_str());
    }
    std::fflush(stdout);
}

/// 生成可校验的伪随机负载（固定种子 ⇒ 每次跑出来都一样）。
std::string makePayload(size_t n) {
    std::string s;
    s.reserve(n);
    unsigned int x = 12345;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1103515245u + 12345u;
        s.push_back(static_cast<char>((x >> 16) & 0xFF));
    }
    return s;
}

#ifdef _WIN32
using Sock = SOCKET;
constexpr Sock kBadSock = INVALID_SOCKET;
void closeSock(Sock s) { ::closesocket(s); }
#else
using Sock = int;
constexpr Sock kBadSock = -1;
void closeSock(Sock s) { ::close(s); }
#endif

/// 只支持「读 Range 头 + 返回对应片段」的最小 HTTP 服务（用于断点续传与分片测试）。
class TestServer {
public:
    /// 启动；payload = 要提供的字节；supportRange = 是否认 Range 头。
    bool start(const std::string& payload, bool supportRange) {
        payload_ = payload;
        supportRange_ = supportRange;
        listenSock_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenSock_ == kBadSock) return false;
        int reuse = 1;
        ::setsockopt(listenSock_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse),
                     sizeof(reuse));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listenSock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return false;
        if (::listen(listenSock_, 8) != 0) return false;
        socklen_t len = sizeof(addr);
        if (::getsockname(listenSock_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return false;
        port_ = ntohs(addr.sin_port);
        running_ = true;
        thread_ = std::thread([this] { loop(); });
        return true;
    }

    void stop() {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        if (listenSock_ != kBadSock) { closeSock(listenSock_); listenSock_ = kBadSock; }
    }

    std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/f.bin"; }
    /// 302 入口地址：请求它 ⇒ 服务端回 302 跳到 redirectTarget_。
    std::string redirectUrl() const { return "http://127.0.0.1:" + std::to_string(port_) + "/redirect"; }
    /// 设置 302 的目标（绝对地址）；空串 ⇒ 不做跳转。
    void setRedirectTarget(const std::string& abs) { redirectTarget_ = abs; }
    /// 最后一次收到的请求原文（给测试断言请求头用）。
    std::string lastRequest() const {
        std::lock_guard<std::mutex> g(reqMu_);
        return lastRequest_;
    }
    void setTruncate(bool on) { truncate_ = on; }
    long long served() const { return served_.load(); }
    /// 收到的请求总数（跳转请求 + 取数据请求）。
    long long requests() const { return requests_.load(); }
    /// 跳转端点被请求的次数（最终地址复用后，这个数应远小于分片数）。
    long long redirectHits() const { return redirectHits_.load(); }

private:
    void loop() {
        while (running_.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(listenSock_, &rfds);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 100000;
            const int n = ::select(static_cast<int>(listenSock_) + 1, &rfds, nullptr, nullptr, &tv);
            if (n <= 0) continue;
            Sock c = ::accept(listenSock_, nullptr, nullptr);
            if (c == kBadSock) continue;
            handle(c);
            closeSock(c);
        }
    }

    /// 取请求里的路径（"/f.bin" 这种）。
    static std::string requestPath(const std::string& req) {
        const size_t sp = req.find(' ');
        const size_t ep = (sp == std::string::npos) ? std::string::npos : req.find(' ', sp + 1);
        if (sp == std::string::npos || ep == std::string::npos) return std::string();
        return req.substr(sp + 1, ep - sp - 1);
    }

    /// 命中跳转路径 ⇒ 回 302 并返回 true（这个连接已处理完）。
    bool serveRedirect(Sock c, const std::string& req) {
        if (redirectTarget_.empty() || requestPath(req) != "/redirect") return false;
        const std::string head = "HTTP/1.1 302 Found\r\nLocation: " + redirectTarget_ +
                                 "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        ::send(c, head.data(), static_cast<int>(head.size()), 0);
        redirectHits_++;
        return true;
    }

    /// 读请求头 → 解析 Range → 回数据。
    void handle(Sock c) {
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos) {
            const int n = ::recv(c, buf, sizeof(buf), 0);
            if (n <= 0) return;
            req.append(buf, static_cast<size_t>(n));
        }
        if (serveRedirect(c, req)) return;
        requests_++;
        {
            std::lock_guard<std::mutex> g(reqMu_);
            lastRequest_ = req;
        }
        long long start = 0;
        long long end = static_cast<long long>(payload_.size()) - 1;
        bool partial = false;
        const size_t rp = req.find("Range: bytes=");
        if (rp != std::string::npos && supportRange_) {
            const size_t dash = req.find('-', rp);
            const size_t eol = req.find("\r\n", rp);
            start = std::atoll(req.substr(rp + 13, dash - rp - 13).c_str());
            if (eol != std::string::npos) end = std::atoll(req.substr(dash + 1, eol - dash - 1).c_str());
            if (end > static_cast<long long>(payload_.size()) - 1)
                end = static_cast<long long>(payload_.size()) - 1;
            partial = true;
        }
        const size_t count = static_cast<size_t>(end - start + 1);
        std::string head;
        if (partial) {
            head = "HTTP/1.1 206 Partial Content\r\nContent-Type: application/octet-stream\r\n"
                   "Accept-Ranges: bytes\r\nContent-Range: bytes " + std::to_string(start) + "-" +
                   std::to_string(end) + "/" + std::to_string(payload_.size()) + "\r\n" +
                   "Content-Length: " + std::to_string(count) + "\r\nConnection: close\r\n\r\n";
        } else {
            head = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                   "Content-Length: " + std::to_string(payload_.size()) +
                   "\r\nConnection: close\r\n\r\n";
        }
        ::send(c, head.data(), static_cast<int>(head.size()), 0);
        size_t sendBytes = count;
        if (truncate_.load() && !partial) sendBytes = count / 2;
        if (truncate_.load() && partial) sendBytes = count / 2;
        const std::string body = payload_.substr(static_cast<size_t>(start), sendBytes);
        ::send(c, body.data(), static_cast<int>(body.size()), 0);
        served_ += static_cast<long long>(body.size());
    }

    std::string payload_;
    bool supportRange_ = false;
    std::string redirectTarget_;
    mutable std::mutex reqMu_;
    std::string lastRequest_;
    std::atomic<bool> running_{false};
    std::atomic<bool> truncate_{false};
    std::atomic<long long> served_{0};
    std::atomic<long long> requests_{0};
    std::atomic<long long> redirectHits_{0};
    Sock listenSock_ = kBadSock;
    int port_ = 0;
    std::thread thread_;
};

std::string tempDir(const std::string& name) {
    const std::string dir = std::filesystem::temp_directory_path().string() + "/memoc_dl_test_" + name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

bool readFile(const std::string& path, std::string* out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[8192];
    size_t n;
    out->clear();
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

/// 组一个下载请求（省得每个用例重复三行赋值）。
TaskRequest makeRequest(const std::string& url, const std::string& dir, const std::string& name) {
    TaskRequest req;
    req.url = url;
    req.dir_path = dir;
    req.file_name = name;
    return req;
}

/// 进度回调里的终态码（1=完成 2=失败 0=其它）。
int terminalOf(const Progress& p) {
    if (p.state == agent::download::core::TaskState::Completed) return 1;
    if (p.state == agent::download::core::TaskState::Failed) return 2;
    return 0;
}

}  // namespace
// ---- 1. 单流下载（服务端不支持 Range）----
void testSingleStream(const std::string& payload) {
    TestServer srv;
    srv.start(payload, false);
    const std::string dir = tempDir("single");
    TaskRequest req = makeRequest(srv.url(), dir, "single.bin");
    req.config.chunk_threads = 4;
    req.config.chunk_size = 256 * 1024;
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/single.bin", &got);
    check(terminal.load() == 1, "单流下载：任务完成");
    check(ok && got == payload, "单流下载：落盘字节与源一致");
    srv.stop();
}

// ---- 2. 多线程分片（服务端支持 Range）----
void testChunked(const std::string& payload) {
    TestServer srv;
    srv.start(payload, true);
    const std::string dir = tempDir("chunked");
    TaskRequest req = makeRequest(srv.url(), dir, "chunked.bin");
    req.config.chunk_threads = 4;
    req.config.chunk_size = 256 * 1024;
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/chunked.bin", &got);
    check(terminal.load() == 1, "分片下载：任务完成");
    check(ok && got == payload, "分片下载：落盘字节与源一致（分片顺序正确）");
    srv.stop();
}

// ---- 3. 中途断开 ⇒ 失败且保留 .part；续传后一致 ----
void testResume(const std::string& payload) {
    TestServer srv;
    srv.start(payload, true);
    const std::string dir = tempDir("resume");
    TaskRequest req = makeRequest(srv.url(), dir, "resume.bin");
    req.config.chunk_threads = 2;
    req.config.chunk_size = 256 * 1024;
    req.config.max_retries = 0;
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    srv.setTruncate(true);
    task.start();
    task.join();
    const bool partLeft = std::filesystem::exists(dir + "/resume.bin.part");
    check(terminal.load() == 2, "中途断开：任务判失败");
    check(partLeft, "中途断开：保留 .part 供续传");

    srv.setTruncate(false);
    std::atomic<int> terminal2{0};
    Task task2(req, [&](const Progress& p) { terminal2 = terminalOf(p); });
    task2.start();
    task2.join();
    std::string got;
    const bool ok = readFile(dir + "/resume.bin", &got);
    check(terminal2.load() == 1, "续传：任务完成");
    check(ok && got == payload, "续传：落盘字节与源一致（续传补齐剩余部分）");
    srv.stop();
}

// ---- 4. 暂停 ⇒ 进 Paused、保留字节、落断点状态 ----
void testPause(const std::string& payload) {
    TestServer srv;
    srv.start(payload, true);
    const std::string dir = tempDir("pause");
    TaskRequest req = makeRequest(srv.url(), dir, "pause.bin");
    req.config.chunk_threads = 2;
    req.config.chunk_size = 64 * 1024;
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) {
        if (p.state == agent::download::core::TaskState::Paused) terminal = 3;
        if (p.state == agent::download::core::TaskState::Completed) terminal = 1;
    });
    task.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    task.pause();
    task.join();
    check(terminal.load() == 3, "暂停：任务进入 Paused");
    check(task.downloaded() > 0, "暂停：已下字节被保留");
    check(std::filesystem::exists(dir + "/pause.bin.dlstate"), "暂停：断点状态文件已落盘");
    srv.stop();
}

// ---- 5. manager：download.db 落库 + 删除进垃圾箱 + 清空 ----
void testManager(const std::string& payload) {
    const std::string root = tempDir("mgr");
    DownloadManager& mgr = DownloadManager::instance();
    check(mgr.init(root), "manager：初始化 download.db");
    TestServer srv;
    srv.start(payload, true);
    agent::download::manager::DownloadRequest dreq;
    dreq.url = srv.url();
    dreq.fileName = "mgr.bin";
    dreq.tag = "test:download";
    std::string err;
    const long long id = mgr.enqueue(dreq, &err);
    check(id > 0, "manager：入队返回 id");
    for (int i = 0; i < 100 && mgr.get(id, &err).state != "completed"; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const DownloadRow done = mgr.get(id, &err);
    check(done.state == "completed", "manager：任务跑到 completed");
    check(done.downloadedBytes == static_cast<long long>(payload.size()),
          "manager：已下载字节数正确");
    check(std::filesystem::exists(done.filePath), "manager：目标文件存在");
    check(mgr.remove(id, false, &err), "manager：删除（只删列表）");
    check(mgr.get(id, &err).state == "trashed", "manager：删除后进垃圾箱");
    check(std::filesystem::exists(done.filePath), "manager：只删列表时本地文件保留");
    int removed = 0;
    check(mgr.clearTrash(&removed, &err), "manager：清空垃圾箱");
    check(removed == 1, "manager：清空垃圾箱删掉 1 条");
    check(mgr.get(id, &err).id == 0, "manager：清空后记录消失");
    check(std::filesystem::exists(done.filePath), "manager：清空垃圾箱保留本地文件");
    srv.stop();
}

// ---- 6. 多源并发：同一份文件的主源 + 镜像，分片跨源分摊 ----
void testMultiSource(const std::string& payload) {
    TestServer primary;
    TestServer mirror;
    primary.start(payload, true);
    mirror.start(payload, true);
    const std::string dir = tempDir("multisrc");
    TaskRequest req = makeRequest(primary.url(), dir, "multi.bin");
    req.config.chunk_threads = 4;
    req.config.chunk_size = 64 * 1024;
    req.mirror_urls.push_back(mirror.url());
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/multi.bin", &got);
    check(terminal.load() == 1, "多源：任务完成");
    check(ok && got == payload, "多源：落盘字节与源一致（跨源拼装顺序正确）");
    check(primary.served() > 0 && mirror.served() > 0,
          "多源：主源与镜像都出了字节（分片跨源分摊）");
    primary.stop();
    mirror.stop();
}

// ---- 7. 主源不可达 ⇒ 镜像兜底 ----
void testMirrorFallback(const std::string& payload) {
    TestServer dead;
    dead.start(payload, true);
    const std::string deadUrl = dead.url();
    dead.stop();
    TestServer mirror;
    mirror.start(payload, true);
    const std::string dir = tempDir("fallback");
    TaskRequest req = makeRequest(deadUrl, dir, "fallback.bin");
    req.config.chunk_threads = 2;
    req.config.chunk_size = 256 * 1024;
    req.mirror_urls.push_back(mirror.url());
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/fallback.bin", &got);
    check(terminal.load() == 1, "镜像兜底：主源连不上时任务仍完成");
    check(ok && got == payload, "镜像兜底：落盘字节与源一致");
    mirror.stop();
}

// ---- 8. 总长不一致 ⇒ 该源不是同一份文件，必须被跳过 ----
void testMirrorSizeMismatch(const std::string& payload) {
    TestServer primary;
    TestServer other;
    primary.start(payload, true);
    other.start(payload + "different-size", true);
    const std::string dir = tempDir("mismatch");
    TaskRequest req = makeRequest(primary.url(), dir, "mismatch.bin");
    req.config.chunk_threads = 2;
    req.config.chunk_size = 256 * 1024;
    req.mirror_urls.push_back(other.url());
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/mismatch.bin", &got);
    check(terminal.load() == 1, "总长不一致：任务按主源完成");
    check(ok && got == payload, "总长不一致：落盘字节只来自主源");
    // 该源仍会被探测一次（Range: bytes=0-0 ⇒ 服务端只回 1 字节），但不得拿到任何分片数据。
    check(other.served() <= 1, "总长不一致：不是同一份文件的源被跳过（只探测，未取分片数据）");
    primary.stop();
    other.stop();
}

// ---- 9. 302 跳转下载：主源回 302 ⇒ 要跟跳转，落盘字节与源一致 ----
void testRedirect(const std::string& payload) {
    TestServer srv;
    srv.start(payload, true);
    srv.setRedirectTarget(srv.url());
    const std::string dir = tempDir("redirect");
    TaskRequest req = makeRequest(srv.redirectUrl(), dir, "redirect.bin");
    req.config.chunk_threads = 4;
    req.config.chunk_size = 64 * 1024;
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/redirect.bin", &got);
    check(terminal.load() == 1, "302 跳转：任务完成");
    check(ok && got == payload, "302 跳转：落盘字节与源一致（跟跳后拿到的是最终地址的文件）");
    srv.stop();
}

// ---- 10. 302 跳到不可达地址 ⇒ 任务判失败（不能静默算成功） ----
void testRedirectDeadTarget(const std::string& payload) {
    TestServer dead;
    dead.start(payload, true);
    const std::string deadUrl = dead.url();
    dead.stop();
    TestServer srv;
    srv.start(payload, true);
    srv.setRedirectTarget(deadUrl);
    const std::string dir = tempDir("redirect_dead");
    TaskRequest req = makeRequest(srv.redirectUrl(), dir, "redirect_dead.bin");
    req.config.chunk_threads = 2;
    req.config.chunk_size = 256 * 1024;
    req.config.max_retries = 0;
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    check(terminal.load() == 2, "302 跳到不可达地址：任务判失败");
    srv.stop();
}

// ---- 11. 额外请求头：任务级 headers 要真的发出去，且显式 Accept 覆盖默认的 */* ----
void testExtraHeaders(const std::string& payload) {
    TestServer srv;
    srv.start(payload, true);
    const std::string dir = tempDir("headers");
    TaskRequest req = makeRequest(srv.url(), dir, "headers.bin");
    req.config.chunk_threads = 2;
    req.config.chunk_size = 256 * 1024;
    req.headers.emplace_back("Accept", "application/octet-stream");
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/headers.bin", &got);
    check(terminal.load() == 1, "额外请求头：任务完成");
    check(ok && got == payload, "额外请求头：落盘字节与源一致");
    const std::string last = srv.lastRequest();
    check(last.find("Accept: application/octet-stream") != std::string::npos,
          "额外请求头：请求里带上了声明的 Accept");
    check(last.find("Accept: */*") == std::string::npos,
          "额外请求头：显式 Accept 覆盖了默认的 */*");
    srv.stop();
}

// ---- 12. 跳转最终地址复用：多分片只解析少数几次跳转（省往返 + 不打爆 API 配额）----
void testRedirectReuse(const std::string& payload) {
    TestServer srv;
    srv.start(payload, true);
    srv.setRedirectTarget(srv.url());
    const std::string dir = tempDir("redir_reuse");
    TaskRequest req = makeRequest(srv.redirectUrl(), dir, "redir_reuse.bin");
    req.config.chunk_threads = 4;
    req.config.chunk_size = 64 * 1024;
    std::atomic<int> terminal{0};
    Task task(req, [&](const Progress& p) { terminal = terminalOf(p); });
    task.start();
    task.join();
    std::string got;
    const bool ok = readFile(dir + "/redir_reuse.bin", &got);
    check(terminal.load() == 1, "跳转复用：任务完成");
    check(ok && got == payload, "跳转复用：落盘字节与源一致");
    check(srv.requests() > 20, "跳转复用：载荷确实被切成了多片");
    check(srv.redirectHits() <= 2,
          "跳转复用：跳转端点只被探测阶段请求了 1 次（分片直接用最终地址）");
    srv.stop();
}

int main() {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    const std::string payload = makePayload(3 * 1024 * 1024 + 12345);
    std::printf("== download_test ==\n");
    testSingleStream(payload);
    testChunked(payload);
    testResume(payload);
    testPause(payload);
    testManager(payload);
    testMultiSource(payload);
    testMirrorFallback(payload);
    testMirrorSizeMismatch(payload);
    testRedirect(payload);
    testRedirectDeadTarget(payload);
    testExtraHeaders(payload);
    testRedirectReuse(payload);
    std::printf("---- 通过 %d / 失败 %d ----\n", g_pass, g_fail);
#ifdef _WIN32
    WSACleanup();
#endif
    return g_fail == 0 ? 0 : 1;
}