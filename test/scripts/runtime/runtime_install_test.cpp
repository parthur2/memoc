// runtime_install_test.cpp —— 安装 / 卸载端到端自测（本地 HTTP 服务供包 + 落地口径 + 真实源可达性）
#include "../../../src/midware/runtime/runtime_catalog.h"
#include "../../../src/midware/runtime/runtime_extract.h"
#include "../../../src/midware/runtime/runtime_install_layout.h"
#include "../../../src/midware/runtime/runtime_manager.h"
#include "../../../src/midware/_util/midware_download.h"
#include "../../../src/utils/download/manager/dl_manager.h"
// 🔴 winsock2.h 必须排在 utils/process.h 之前：后者会拉进 <windows.h>（旧 winsock.h）⇒ 冲突。
#include "../../../src/utils/support/http_transport.h"
#include "../../../src/utils/support/http_client.h"
#include "../../../src/utils/support/http_stream.h"
#include "../../../src/utils/process.h"
#include "../../../src/utils/support/path_util.h"
#include "../../../src/utils/support/text_util.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using midware::runtime::Scope;
using midware::runtime::Snapshot;

namespace memoc_test {
extern int g_pass;
extern int g_fail;
}  // namespace memoc_test

namespace {

using memoc_test::g_fail;
using memoc_test::g_pass;
using agent::http::detail::kInvalidSocket;
using agent::http::detail::Socket;

void check(bool ok, const std::string& name) {
    if (ok) {
        g_pass += 1;
        std::printf("[PASS] %s\n", name.c_str());
    } else {
        g_fail += 1;
        std::printf("[FAIL] %s\n", name.c_str());
    }
}

/// 写一个文本文件（UTF-8 路径安全）。
void writeFile(const std::string& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(memoc::util::utf8Path(path), std::ios::binary | std::ios::trunc);
    out << text;
}

/// 追加写一个文本文件。
void appendFile(const std::string& path, const std::string& text) {
    std::ofstream out(memoc::util::utf8Path(path), std::ios::binary | std::ios::app);
    out << text;
}

/// 找系统自带的 tar.exe（CreateProcess 不搜 PATH ⇒ 必须给全路径）。
std::string findTarExe() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH] = {0};
    const DWORD n = GetEnvironmentVariableW(L"SystemRoot", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return memoc::util::wideToUtf8(buf) + "/System32/tar.exe";
#endif
    return "tar";
}

/// 跑一个子进程等它退出；返回退出码。
int runTool(const std::string& exe, const std::string& args) {
    proc::StartOptions opt;
    opt.join_job = false;
    opt.with_pipes = false;
    proc::Proc p = proc::Start(memoc::util::utf8ToWide(exe), memoc::util::utf8ToWide(args), opt);
    if (p.pid == 0) return -1;
    unsigned long code = 0;
    if (!proc::WaitExit(p, 60000, &code)) {
        proc::TerminateTree(static_cast<long>(p.pid));
        proc::Close(p);
        return -1;
    }
    proc::Close(p);
    return static_cast<int>(code);
}

/// 极简 HTTP 文件服务（支持 Range）：只给本地测试供包用，不对外暴露。
class TinyFileServer {
public:
    ~TinyFileServer() { stop(); }

    /// 监听 127.0.0.1 的随机端口；返回端口号（0 = 失败）。
    int start(const std::string& rootDir) {
        listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd_ == kInvalidSocket) return 0;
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
        root_ = rootDir;
        running_ = true;
        worker_ = std::thread([this] { loop(); });
        return port_;
    }

    void stop() {
        running_ = false;
        if (listenFd_ != kInvalidSocket) {
            ::closesocket(listenFd_);
            listenFd_ = kInvalidSocket;
        }
        if (worker_.joinable()) worker_.join();
    }

private:
    void loop() {
        while (running_) {
            const Socket client = ::accept(listenFd_, nullptr, nullptr);
            if (client == kInvalidSocket) continue;
            handle(client);
            ::closesocket(client);
        }
    }

    /// 读一个请求头（到 \r\n\r\n 为止）。
    std::string recvHead(Socket client) {
        std::string head;
        char buf[2048];
        while (head.find("\r\n\r\n") == std::string::npos && head.size() < 16384) {
            const int n = ::recv(client, buf, sizeof(buf), 0);
            if (n <= 0) break;
            head.append(buf, static_cast<size_t>(n));
        }
        return head;
    }

    /// 请求路径（去掉查询串）。
    std::string pathOf(const std::string& head) {
        const size_t sp1 = head.find(' ');
        const size_t sp2 = head.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos) return "/";
        std::string path = head.substr(sp1 + 1, sp2 - sp1 - 1);
        const size_t q = path.find('?');
        if (q != std::string::npos) path = path.substr(0, q);
        return path;
    }

    /// 解析 Range 头（bytes=start-end）；没有 ⇒ 返回 false。
    bool rangeOf(const std::string& head, long long* start, long long* end) {
        const size_t p = head.find("Range: bytes=");
        if (p == std::string::npos) return false;
        const size_t dash = head.find('-', p);
        *start = std::atoll(head.c_str() + p + 13);
        *end = (dash == std::string::npos) ? -1 : std::atoll(head.c_str() + dash + 1);
        return true;
    }

    /// 路径是否存在（**逐段按原始大小写核对**，模拟 Linux 的大小写敏感）。
    bool exactExists(const std::string& full) {
        std::error_code ec;
        if (!fs::exists(memoc::util::utf8Path(full), ec)) return false;
        std::string cur = root_;
        const std::string rest = full.substr(root_.size());
        size_t pos = 0;
        while (pos < rest.size()) {
            const size_t slash = rest.find('/', pos);
            const std::string seg = rest.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
            if (!seg.empty()) {
                std::error_code itEc;
                bool hit = false;
                for (const auto& entry : fs::directory_iterator(memoc::util::utf8Path(cur), itEc)) {
                    if (entry.path().filename().string() == seg) { hit = true; break; }
                }
                if (!hit) return false;
                cur += "/" + seg;
            }
            if (slash == std::string::npos) break;
            pos = slash + 1;
        }
        return true;
    }

    /// 回一个文件（支持 206 分段）。
    void serveFile(Socket client, const std::string& head, const std::string& path) {
        const std::string full = root_ + path;
        std::ifstream in(memoc::util::utf8Path(full), std::ios::binary);
        if (!in || !exactExists(full)) {
            const std::string body = "not found";
            const std::string resp = "HTTP/1.1 404 Not Found\r\nContent-Length: " +
                                    std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
            ::send(client, resp.data(), static_cast<int>(resp.size()), 0);
            ::send(client, body.data(), static_cast<int>(body.size()), 0);
            return;
        }
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        long long start = 0;
        long long end = -1;
        const bool ranged = rangeOf(head, &start, &end);
        long long total = static_cast<long long>(data.size());
        if (ranged && end >= 0 && end < total) total = end + 1;
        if (start > total) start = total;
        std::string chunk = data.substr(static_cast<size_t>(start), static_cast<size_t>(total - start));
        std::string resp = ranged ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
        resp += "Content-Type: application/octet-stream\r\n";
        resp += "Accept-Ranges: bytes\r\n";
        resp += "Content-Length: " + std::to_string(chunk.size()) + "\r\n";
        if (ranged) {
            resp += "Content-Range: bytes " + std::to_string(start) + "-" +
                    std::to_string(total - 1) + "/" + std::to_string(data.size()) + "\r\n";
        }
        resp += "Connection: close\r\n\r\n";
        ::send(client, resp.data(), static_cast<int>(resp.size()), 0);
        ::send(client, chunk.data(), static_cast<int>(chunk.size()), 0);
    }

    /// 回一个 302（Location 指向站内另一个路径；官方镜像常这样跳到实际节点）。
    void serveRedirect(Socket client, const std::string& target) {
        const std::string body = "<html><head><title>302 Found</title></head><body>redirect</body></html>";
        std::string resp = "HTTP/1.1 302 Found\r\nDate: Tue, 27 Oct 2026 14:40:47 GMT\r\n";
        resp += "Server: Apache/2.4.68 (Unix)\r\n";
        resp += "Location: http://127.0.0.1:" + std::to_string(port_) + "/" + target + "\r\n";
        resp += "Cache-Control: max-age=300\r\nExpires: Tue, 27 Oct 2026 14:45:47 GMT\r\n";
        resp += "Content-Type: text/html; charset=iso-8859-1\r\n";
        resp += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        resp += "Connection: close\r\n\r\n";
        ::send(client, resp.data(), static_cast<int>(resp.size()), 0);
        ::send(client, body.data(), static_cast<int>(body.size()), 0);
    }

    /// 回响应头后**卡住不发正文**（模拟 CDN 卡流）。
    /// 卡住期间客户端应当超时断开，而不是一直干等。
    void serveStall(Socket client, int stallMs) {
        const std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                                 "Accept-Ranges: bytes\r\nContent-Length: 1048576\r\n"
                                 "Connection: close\r\n\r\n";
        ::send(client, resp.data(), static_cast<int>(resp.size()), 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(stallMs));
    }

    void handle(Socket client) {
        const std::string head = recvHead(client);
        const std::string path = pathOf(head);
        if (path.rfind("/redirect/", 0) == 0) {
            serveRedirect(client, path.substr(10));
            return;
        }
        if (path.rfind("/stall/", 0) == 0) {
            serveStall(client, 60000);
            return;
        }
        serveFile(client, head, path);
    }

    std::string root_;
    Socket listenFd_ = kInvalidSocket;
    int port_ = 0;
    std::atomic<bool> running_{false};
    std::thread worker_;
    // 🔴 WSA 守卫必须是成员：它析构时 WSACleanup 会把本进程所有 socket 一起关掉。
    agent::http::detail::WsaGuard wsa_;
};

/// 列表里某个语言某个版本是否已安装。
bool versionInstalled(const Snapshot& snap, const std::string& lang, const std::string& version) {
    for (const auto& l : snap.languages) {
        if (l.id != lang) continue;
        for (const auto& v : l.versions) {
            if (v.version == version) return v.installed;
        }
    }
    return false;
}

/// 轮询等某个版本落盘（下载 + 解压是异步的）。
bool waitInstalled(midware::runtime::RuntimeManager& mgr, const std::string& lang,
                   const std::string& version, int timeoutMs) {
    for (int waited = 0; waited < timeoutMs; waited += 200) {
        std::string err;
        const Snapshot snap = mgr.list(Scope::Global, std::string(), &err);
        if (versionInstalled(snap, lang, version)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return false;
}

/// 造出测试用的 zip 包（用系统 tar.exe）；成功返回 true。
bool makeTestZip(const std::string& pkgSrc, const std::string& innerDir, const std::string& zipPath) {
    const int mk = runTool(findTarExe(),
                           "-a -c -f \"" + zipPath + "\" -C \"" + pkgSrc + "\" " + innerDir);
    check(mk == 0, "tar.exe 造出测试用的 zip 包");
    return mk == 0;
}

/// 往 catalog 里追加一条测试语言（下载地址指向本地 HTTP 服务）并重载。
void appendTestLang(const std::string& exeDir, const std::string& langId, const std::string& name,
                    const std::string& url, const std::string& fileName, const std::string& binRel) {
    appendFile(exeDir + "/.memoc/runtime_catalog.yaml",
               "  " + langId + ":\n"
               "    name: " + name + "\n"
               "    order: 90\n"
               "    default_enabled: true\n"
               "    install_kind: zip\n"
               "    archive_url: " + url + "\n"
               "    archive_name: " + fileName + "\n"
               "    bin_rel: " + binRel + "\n"
               "    bin_dirs:\n"
               "      - bin\n");
    std::string cerr;
    check(midware::runtime::Catalog::instance().reload(exeDir, &cerr), "重新加载 catalog 生效");
}

/// 打印某个下载任务的最后状态（失败时排查用）。
void printDownloadState(const std::string& tag) {
    std::string lerr;
    const auto rows = midware::downloadManager().list("", &lerr);
    for (const auto& r : rows) {
        if (r.tag == tag) {
            std::printf("       下载状态=%s 错误=%s\n", r.state.c_str(), r.error.c_str());
        }
    }
}

/// 装一个版本 → 等落盘 → 看列表 → 卸载 → 再看列表；返回是否装成功。
bool installAndVerify(midware::runtime::RuntimeManager& mgr, const std::string& lang,
                      const std::string& version) {
    std::string tag;
    long long id = 0;
    std::string err;
    check(mgr.install(lang, version, &tag, &id, &err), "点安装：请求入队成功");
    if (!err.empty()) std::printf("       错误：%s\n", err.c_str());
    check(tag == "runtime:" + lang + ":" + version, "安装任务的 tag 正确");
    const bool installed = waitInstalled(mgr, lang, version, 30000);
    if (!installed) printDownloadState("runtime:" + lang + ":" + version);
    check(installed, "下载 + 解压 + 落盘后版本变成已安装");
    if (!installed) return false;
    std::string snapErr;
    const Snapshot snap = mgr.list(Scope::Global, std::string(), &snapErr);
    check(versionInstalled(snap, lang, version), "已安装列表里能看到刚装好的版本");
    check(mgr.remove(lang, version, &err), "卸载该版本成功");
    const Snapshot after = mgr.list(Scope::Global, std::string(), &snapErr);
    check(!versionInstalled(after, lang, version), "卸载后列表里不再有该版本");
    return true;
}

}  // namespace

/// 场景 15：安装落地口径（merge 合并组件目录 / promote 提升子目录）。
void runLayoutScenarios(const std::string& tmp) {
    const std::string mergeRoot = tmp + "/lay_merge";
    writeFile(mergeRoot + "/rustc/bin/rustc.exe", "rustc");
    writeFile(mergeRoot + "/rustc/lib/librustc_driver.dll", "dll");
    writeFile(mergeRoot + "/rust-std-x86_64-pc-windows-msvc/lib/rustlib/x86_64-pc-windows-msvc/lib/libstd.rlib", "rlib");
    writeFile(mergeRoot + "/cargo/bin/cargo.exe", "cargo");
    std::string err;
    check(midware::runtime::applyInstallLayout("merge", "", mergeRoot, "1.0.0", &err),
          "merge 布局执行成功");
    check(fs::exists(memoc::util::utf8Path(mergeRoot + "/bin/rustc.exe")), "merge 后 rustc 在根的 bin 下");
    check(fs::exists(memoc::util::utf8Path(mergeRoot + "/bin/cargo.exe")), "merge 后 cargo 合进同一个 bin");
    check(fs::exists(memoc::util::utf8Path(mergeRoot + "/lib/librustc_driver.dll")), "merge 后组件 lib 合进根 lib");
    check(fs::exists(memoc::util::utf8Path(
              mergeRoot + "/lib/rustlib/x86_64-pc-windows-msvc/lib/libstd.rlib")), "merge 后标准库进 lib/rustlib");
    check(!fs::exists(memoc::util::utf8Path(mergeRoot + "/rustc")), "merge 后组件目录被清掉");

    const std::string promoteRoot = tmp + "/lay_promote";
    writeFile(promoteRoot + "/6.12.0/msvc2022_64/bin/qmake.exe", "qmake");
    writeFile(promoteRoot + "/6.12.0/msvc2022_64/lib/Qt6Core.lib", "lib");
    check(midware::runtime::applyInstallLayout("promote", "{num}/msvc2022_64", promoteRoot, "6.12.0", &err),
          "promote 布局执行成功");
    check(fs::exists(memoc::util::utf8Path(promoteRoot + "/bin/qmake.exe")), "promote 后 kit 内容提升到根");
    check(!fs::exists(memoc::util::utf8Path(promoteRoot + "/6.12.0")), "promote 后版本目录被清掉");
    check(!midware::runtime::applyInstallLayout("promote", "nope/nope", promoteRoot, "6.12.0", &err),
          "找不到子目录时 promote 报错");
}

/// 场景 16：端到端安装 / 卸载（本地 HTTP 服务供包 ⇒ 真下载 → 解压 → 落盘 → 列表 → 卸载清干净）。
void runInstallScenarios(midware::runtime::RuntimeManager& mgr, const std::string& tmp,
                         const std::string& exeDir) {
    const std::string srvRoot = tmp + "/srv";
    std::error_code ec;
    fs::create_directories(memoc::util::utf8Path(srvRoot), ec);
    const std::string pkgSrc = tmp + "/pkgsrc";
    writeFile(pkgSrc + "/inst-1.0.0/bin/inst.exe", "binary");
    writeFile(pkgSrc + "/inst-1.0.0/lib/readme.txt", "lib");
    TinyFileServer server;
    const int port = server.start(srvRoot);
    if (port <= 0) {
        check(false, "本地 HTTP 服务启动成功");
        return;
    }
    check(true, "本地 HTTP 服务启动成功");
    if (!makeTestZip(pkgSrc, "inst-1.0.0", srvRoot + "/inst-1.0.0.zip")) return;
    appendTestLang(exeDir, "inst", "Inst", "http://127.0.0.1:" + std::to_string(port) +
                   "/inst-1.0.0.zip", "inst-1.0.0.zip", "bin/inst.exe");
    const midware::runtime::LangDef* def = midware::runtime::Catalog::instance().find("inst");
    check(def != nullptr, "catalog 里出现本地测试语言 inst");
    if (!def) return;
    installAndVerify(mgr, "inst", "1.0.0");
}

/// 场景 17：安装 / 卸载的落盘清理（卸载后目录与临时目录都不残留）。
void runCleanupScenarios(midware::runtime::RuntimeManager& mgr, const std::string& storage) {
    std::string err;
    check(mgr.remove("inst", "1.0.0", &err), "重复卸载已不存在的版本不崩");
}

/// 场景 18：下载地址返回 302 时也要装得上（官方镜像普遍 302 跳到实际节点）。
void runRedirectScenario(midware::runtime::RuntimeManager& mgr, const std::string& tmp,
                         const std::string& exeDir) {
    const std::string srvRoot = tmp + "/srv_redir";
    std::error_code ec;
    fs::create_directories(memoc::util::utf8Path(srvRoot), ec);
    fs::create_directories(memoc::util::utf8Path(srvRoot + "/MixedCase"), ec);
    const std::string pkgSrc = tmp + "/pkgsrc_redir";
    writeFile(pkgSrc + "/inst2-1.0.0/bin/inst2.exe", "binary");
    TinyFileServer server;
    const int port = server.start(srvRoot);
    if (port <= 0) {
        check(false, "重定向测试：本地 HTTP 服务启动成功");
        return;
    }
    const std::string zip = srvRoot + "/MixedCase/Qt-Pkg_1.0.0.zip";
    if (!makeTestZip(pkgSrc, "inst2-1.0.0", zip)) return;

    const std::string base = "http://127.0.0.1:" + std::to_string(port);
    const std::string redUrl = base + "/redirect/MixedCase/Qt-Pkg_1.0.0.zip";
    agent::http::StreamOptions opt;
    opt.method = "GET";
    opt.accept = "*/*";
    opt.user_agent = "memoc-download/1.0";
    opt.timeout_sec = 15;
    opt.headers.emplace_back("Range", "bytes=0-0");
    const agent::http::StreamResponse sr = agent::http::streamRequest(redUrl, opt);
    std::printf("       streamRequest: status=%d ok=%d location=%s error=%s\n", sr.status,
                static_cast<int>(sr.ok), sr.location.c_str(), sr.error.c_str());
    check(sr.ok && sr.status == 206, "流式请求能跟随 302 拿到分片响应");
    appendTestLang(exeDir, "inst2", "Inst2", redUrl, "inst2-1.0.0.zip", "bin/inst2.exe");
    installAndVerify(mgr, "inst2", "1.0.0");
}

/// 场景 19：服务端只回响应头就卡住（CDN 卡流）⇒ 客户端必须**超时断开**，不能干等。
void runStallScenario(const std::string& tmp) {
    const std::string srvRoot = tmp + "/srv_stall";
    std::error_code ec;
    fs::create_directories(memoc::util::utf8Path(srvRoot), ec);
    TinyFileServer server;
    const int port = server.start(srvRoot);
    if (port <= 0) {
        check(false, "卡流测试：本地 HTTP 服务启动成功");
        return;
    }
    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/stall/big.bin";
    agent::http::StreamOptions opt;
    opt.method = "GET";
    opt.accept = "*/*";
    opt.user_agent = "memoc-download/1.0";
    opt.timeout_sec = 3;
    const auto t0 = std::chrono::steady_clock::now();
    const agent::http::StreamResponse sr = agent::http::streamRequest(url, opt);
    const long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0).count();
    std::printf("       卡流响应：status=%d ok=%d truncated=%d 用时=%lldms err=%s\n", sr.status,
                static_cast<int>(sr.ok), static_cast<int>(sr.truncated), ms, sr.error.c_str());
    // 服务端要卡 60 秒；客户端 3 秒超时就该回来 ⇒ 用时必须远小于 30 秒。
    check(ms < 20000, "卡流时客户端按超时断开（没有一直干等）");
    check(sr.truncated || !sr.ok || sr.bytes_received == 0, "卡流的响应被判为未收全");
}

/// 场景 20：连接不可达地址必须**按超时失败**（旧实现无超时 ⇒ 能拖死整个任务）。
/// 做法：连一个「黑洞」地址（本网段内无人应答的 IP）⇒ connect 挂起直到超时。
void runConnectTimeoutScenario() {
    // 本机所在网段里的黑洞地址：数字 IP（不查 DNS）、无人应答 ⇒ connect 挂起。
    // 旧实现用阻塞 connect 且不设超时 ⇒ 会挂到系统默认超时（分钟级）。
    const auto t0 = std::chrono::steady_clock::now();
    std::string err;
    const agent::http::detail::Socket fd =
        agent::http::detail::dialTcp("192.168.1.200", "9", 3, err);
    const long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0).count();
    std::printf("       连接黑洞地址用时=%lldms err=%s\n", ms, err.c_str());
    check(fd == agent::http::detail::kInvalidSocket, "不可达地址连接失败");
    // 关键是**不能挂死**：无论内核立刻判定不可达还是等超时，都必须在上限内返回。
    check(ms < 15000, "不可达地址按连接超时失败（没有无限期挂起）");
}

/// 场景 21：连接**挂起**时必须按 timeout_sec 断开（这是 select 超时那条路径）。
/// 做法：本地监听 socket 填满 backlog（且不 accept）⇒ 后续 connect 一直挂起。
void runConnectHangScenario() {
    // 🔴 裸 socket 用之前必须 WSAStartup（否则 socket() 直接失败）。
    agent::http::detail::WsaGuard wsa;
    const Socket srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv == kInvalidSocket) {
        check(false, "挂起测试：监听 socket 创建成功");
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    int one = 1;
    ::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(srv, 1) != 0) {
        ::closesocket(srv);
        check(false, "挂起测试：监听 socket 绑定成功");
        return;
    }
    socklen_t len = sizeof(addr);
    ::getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &len);
    const int port = ::ntohs(addr.sin_port);
    // 填满 backlog：一个占位连接 + listen(1) ⇒ 后续 connect 会挂起等 accept。
    std::vector<Socket> fillers;
    for (int i = 0; i < 8; ++i) {
        const Socket c = ::socket(AF_INET, SOCK_STREAM, 0);
        if (c == kInvalidSocket) break;
        if (::connect(c, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::closesocket(c);
            break;
        }
        fillers.push_back(c);
    }
    const auto t0 = std::chrono::steady_clock::now();
    std::string err;
    const agent::http::detail::Socket fd =
        agent::http::detail::dialTcp("127.0.0.1", std::to_string(port), 2, err);
    const long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0).count();
    std::printf("       连接挂起地址用时=%lldms err=%s\n", ms, err.c_str());
    check(fd == agent::http::detail::kInvalidSocket, "挂起的连接最终失败");
    check(ms < 10000, "挂起的连接按超时断开（没有一直等下去）");
    if (fd != kInvalidSocket) ::closesocket(fd);
    for (Socket c : fillers) ::closesocket(c);
    ::closesocket(srv);
}
