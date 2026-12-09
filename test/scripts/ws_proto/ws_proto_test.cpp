// ws_proto_test.cpp —— WS 事件通道（/ws）真实 socket 协议回归
// 覆盖：握手 / 订阅 / 隔离 / 续传 / hello 帧 / 会话状态广播 / 同 sid 顶替 / 空闲判死 / 心跳 / 关闭（真 socket + 真线程）。
// 契约真源：src/utils/ws/ws_protocol.h + src/midware/http/http_events.h；用法见 test/index.md。
#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "midware/http/http_events.h"
#include "utils/ws/ws_frame.h"
#include "utils/ws/ws_handshake.h"
#include "utils/ws/ws_protocol.h"

static int g_total = 0;
static int g_fail = 0;

static void chk(bool cond, const std::string& what, const std::string& got) {
    ++g_total;
    if (cond) {
        std::printf("[PASS] %s\n", what.c_str());
    } else {
        ++g_fail;
        std::printf("[FAIL] %s —— 实际[%s]\n", what.c_str(), got.c_str());
    }
    std::fflush(stdout);
}

// ---------------------------------------------------------------------------
// 极简 WS 客户端：TCP connect + 握手 + 发掩码帧 + 收服务端帧（不带掩码）
// ---------------------------------------------------------------------------
struct WsClient {
    SOCKET      s = INVALID_SOCKET;
    std::string buf;       // 收到的原始字节（握手响应头 + 帧）
    size_t      fpos = 0;  // 帧解析游标（握手头之后）

    ~WsClient() { close(); }

    void close() {
        if (s != INVALID_SOCKET) { ::closesocket(s); s = INVALID_SOCKET; }
    }

    bool dial(int port) {
        s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port   = htons((u_short)port);
        ::inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (::connect(s, (sockaddr*)&a, sizeof(a)) != 0) {
            ::closesocket(s);
            s = INVALID_SOCKET;
            return false;
        }
        return true;
    }

    bool sendRaw(const std::string& r) {
        return ::send(s, r.data(), (int)r.size(), 0) == (int)r.size();
    }

    // 发握手请求；返回 false = 连接失败。key 缺省用 RFC 官方示例值。
    bool handshake(int port, const std::string& path = "/ws",
                   const std::string& origin = "null",
                   const std::string& version = "13",
                   bool withKey = true) {
        if (!dial(port)) return false;
        std::string req = "GET " + path + " HTTP/1.1\r\n";
        req += "Host: 127.0.0.1:" + std::to_string(port) + "\r\n";
        if (withKey) req += "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n";
        req += "Sec-WebSocket-Version: " + version + "\r\n";
        req += "Upgrade: websocket\r\n";
        req += "Connection: Upgrade\r\n";
        if (!origin.empty()) req += "Origin: " + origin + "\r\n";
        req += "\r\n";
        if (!sendRaw(req)) return false;
        // 等响应头（到 \r\n\r\n）
        if (!readSome(2000)) return false;
        const size_t e = buf.find("\r\n\r\n");
        if (e == std::string::npos) return false;
        fpos = e + 4;
        return true;
    }

    // 读一批字节进 buf；超时返回 false。
    bool readSome(int ms) {
        using clk = std::chrono::steady_clock;
        const auto t0 = clk::now();
        for (;;) {
            const int spent = (int)std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count();
            if (spent >= ms) return false;
            fd_set rf;
            FD_ZERO(&rf);
            FD_SET(s, &rf);
            timeval tv{};
            tv.tv_sec  = 0;
            tv.tv_usec = (long)(ms - spent) * 1000;
            if (::select(0, &rf, nullptr, nullptr, &tv) <= 0) continue;
            char tmp[4096];
            const int r = ::recv(s, tmp, (int)sizeof(tmp), 0);
            if (r <= 0) return false;
            buf.append(tmp, r);
            return true;
        }
    }

    // 从游标处切出一帧（服务端帧不带掩码）；数据不够返回 false。
    bool takeFrame(uint8_t& op, std::string& payload) {
        if (buf.size() < fpos + 2) return false;
        const uint8_t b0 = (uint8_t)buf[fpos];
        const uint8_t b1 = (uint8_t)buf[fpos + 1];
        const uint8_t opc = b0 & 0x0F;
        const uint64_t len7 = b1 & 0x7F;
        size_t off = fpos + 2;
        uint64_t len = len7;
        if (len7 == 126) {
            if (buf.size() < off + 2) return false;
            len = ((uint8_t)buf[off] << 8) | (uint8_t)buf[off + 1];
            off += 2;
        } else if (len7 == 127) {
            if (buf.size() < off + 8) return false;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | (uint8_t)buf[off + i];
            off += 8;
        }
        // 服务端帧不带掩码位
        if (b1 & 0x80) return false;
        if (buf.size() < off + len) return false;
        op = opc;
        payload = buf.substr(off, (size_t)len);
        fpos = off + (size_t)len;
        return true;
    }

    // 等一帧指定操作码；超时返回 false。
    bool waitFrame(uint8_t wantOp, std::string& payload, int ms) {
        using clk = std::chrono::steady_clock;
        const auto t0 = clk::now();
        for (;;) {
            uint8_t op = 0;
            std::string p;
            while (takeFrame(op, p)) {
                if (op == wantOp) { payload = p; return true; }
            }
            const int spent = (int)std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count();
            if (spent >= ms) return false;
            if (!readSome(ms - spent)) { /* 超时或对端关闭 → 再试一次解析 */ }
        }
    }

    // 等一帧文本（WS Text）。
    bool waitText(std::string& payload, int ms) { return waitFrame(0x1, payload, ms); }

    // 等一个 JSON 里 "t" 等于 wantT 的文本帧（跳过其它帧）。
    bool waitJsonT(const std::string& wantT, std::string& out, int ms) {
        using clk = std::chrono::steady_clock;
        const auto t0 = clk::now();
        for (;;) {
            uint8_t op = 0;
            std::string p;
            while (takeFrame(op, p)) {
                if (op == 0x1 && p.find("\"" + wantT + "\"") != std::string::npos) { out = p; return true; }
            }
            const int spent = (int)std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count();
            if (spent >= ms) return false;
            readSome(ms - spent);
        }
    }

    bool sendText(const std::string& payload) {
        return sendRaw(midware::ws::encodeMaskedFrame(midware::ws::Opcode::Text, payload));
    }

    bool sendClose() {
        return sendRaw(midware::ws::encodeMaskedFrame(midware::ws::Opcode::Close, ""));
    }

    std::string head() const {
        const size_t e = buf.find("\r\n\r\n");
        return e == std::string::npos ? buf : buf.substr(0, e + 4);
    }
};

// 从 JSON 文本里取一个字符串字段值（够用即可：本测试的字段都是简单值）。
static std::string jstr(const std::string& j, const std::string& key) {
    const std::string k = "\"" + key + "\":\"";
    const size_t p = j.find(k);
    if (p == std::string::npos) return "";
    const size_t q = j.find('"', p + k.size());
    if (q == std::string::npos) return "";
    return j.substr(p + k.size(), q - p - k.size());
}

static long long jint(const std::string& j, const std::string& key) {
    const std::string k = "\"" + key + "\":";
    const size_t p = j.find(k);
    if (p == std::string::npos) return -1;
    return atoll(j.c_str() + p + k.size());
}

// 与服务端对齐：发一条 ping 并等 pong ⇒ 之前同连接发出的命令（sub/unsub）必已被处理。
// （同一连接上的帧是**有序**处理的 ⇒ 这是一条可靠的同步屏障。）
static bool syncWithServer(WsClient& c) {
    c.sendText(midware::ws::makePing());
    std::string p;
    return c.waitJsonT("pong", p, 2000);
}


// 握手：101 + Sec-WebSocket-Accept / 404 路径错 / 403 Origin / 426 版本 / 400 缺 Key / 401 令牌
static void test_handshake(int port, const std::string& tokPath) {
    // 握手必须带进程级令牌（WS 通道的能力凭证）⇒ 路径里拼 ?token=。
    {
        WsClient c;
        const bool ok = c.handshake(port, tokPath);
        chk(ok, "握手/连上并收到响应头", ok ? c.head().substr(0, 40) : "连接失败");
        chk(c.head().find("101") != std::string::npos, "握手/回 101 Switching Protocols", c.head());
        chk(c.head().find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos,
            "握手/Sec-WebSocket-Accept 命中 RFC 6455 官方示例", c.head());
    }
    {
        WsClient c;
        c.handshake(port, "/nope");
        chk(c.head().find("404") != std::string::npos, "握手/路径非 /ws → 404", c.head());
    }
    {
        WsClient c;
        c.handshake(port, tokPath, "http://evil.example.com");
        chk(c.head().find("403") != std::string::npos, "握手/Origin 不在白名单 → 403", c.head());
    }
    {
        WsClient c;
        c.handshake(port, tokPath, "file://");
        chk(c.head().find("101") != std::string::npos,
            "握手/Origin: file://（桌面端 UI 的真实来源）→ 101", c.head());
    }
    {
        WsClient c;
        c.handshake(port, tokPath, "null", "8");
        chk(c.head().find("426") != std::string::npos, "握手/Sec-WebSocket-Version 非 13 → 426", c.head());
    }
    {
        WsClient c;
        c.handshake(port, tokPath, "null", "13", false);
        chk(c.head().find("400") != std::string::npos, "握手/缺 Sec-WebSocket-Key → 400", c.head());
    }
    {
        WsClient c;
        c.handshake(port, "/ws");
        chk(c.head().find("401") != std::string::npos, "握手/缺握手令牌 → 401", c.head());
    }
    {
        WsClient c;
        c.handshake(port, "/ws?token=deadbeef");
        chk(c.head().find("401") != std::string::npos, "握手/握手令牌不对 → 401", c.head());
    }
}

// 订阅：publishEvent 后收到 ev 信封（t/sid/seq 原样透传），seq 从 1 单调递增
static void test_subscribe(int port, const std::string& tokPath, WsClient& c1) {
    auto& srv = midware::HttpEventsServer::instance();
    c1.handshake(port, tokPath);
    c1.sendText(midware::ws::makeSubscribe("sA"));
    chk(syncWithServer(c1), "订阅/服务端已处理 sub（ping 得到 pong）", "");
    srv.publishEvent("sA", "{\"t\":\"content\",\"sid\":\"sA\",\"text\":\"hi\"}");
    {
        std::string p;
        const bool got = c1.waitText(p, 2000);
        chk(got, "订阅/publishEvent 后收到 ev 信封", p);
        chk(jstr(p, "t") == "ev", "信封/t=ev", p);
        chk(jstr(p, "sid") == "sA", "信封/sid 正确", p);
        chk(jint(p, "seq") == 1, "信封/seq 从 1 开始", p);
        chk(p.find("\"text\":\"hi\"") != std::string::npos, "信封/原 uipc 事件原样透传", p);
    }
    // 连续投递：seq 单调递增
    srv.publishEvent("sA", "{\"t\":\"content\",\"sid\":\"sA\",\"text\":\"x\"}");
    {
        std::string p;
        const bool got = c1.waitText(p, 2000);
        chk(got && jint(p, "seq") == 2, "信封/seq 单调递增到 2", p);
    }
}

// sid 隔离：两个 sid 各订各的，事件不串台；unsub 后不再收
static void test_sid_isolation(int port, const std::string& tokPath, WsClient& c1) {
    auto& srv = midware::HttpEventsServer::instance();
    WsClient c2;
    c2.handshake(port, tokPath);
    c2.sendText(midware::ws::makeSubscribe("sB"));
    chk(syncWithServer(c2), "隔离/sB 订阅已生效", "");
    srv.publishEvent("sA", "{\"t\":\"content\",\"sid\":\"sA\",\"text\":\"only-a\"}");
    {
        std::string p;
        const bool got = c2.waitText(p, 400);
        chk(!got, "隔离/订阅 sB 的连接收不到 sA 的事件", p);
    }
    {
        std::string p;
        const bool got = c1.waitText(p, 1500);
        chk(got && p.find("only-a") != std::string::npos, "隔离/sA 的连接照常收到自己的事件", p);
    }
}

// 续传：resume(since) 精确补发；缓冲被淘汰时先发 gap
static void test_resume(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    //   🔴 用独立的 sid：同 sid 的第二个订阅者会把第一个**顶替**掉（页面刷新后的去重），
    //      用 sA 会把上面那条连接踢掉 ⇒ 后面的退订用例就拿不到 pong 了。
    //   🔴 用独立的 sid：同 sid 的第二个订阅者会把第一个**顶替**掉（页面刷新后的去重），
    //      用 sA 会把上面那条连接踢掉 ⇒ 后面的退订用例就拿不到 pong 了。
    {
        srv.publishEvent("sRs", "{\"t\":\"content\",\"sid\":\"sRs\",\"text\":\"r0\"}");
        srv.publishEvent("sRs", "{\"t\":\"content\",\"sid\":\"sRs\",\"text\":\"r1\"}");
        WsClient c3;
        c3.handshake(port, tokPath);
        c3.sendText(midware::ws::makeResume("sRs", 1));
        std::vector<std::string> got;
        using clk = std::chrono::steady_clock;
        const auto t0 = clk::now();
        while ((int)std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count() < 1200) {
            uint8_t op = 0;
            std::string p;
            while (c3.takeFrame(op, p)) { if (op == 0x1) got.push_back(p); }
            c3.readSome(100);
        }
        bool hasSeq1 = false, hasSeq2 = false;
        for (const auto& g : got) {
            if (jint(g, "seq") == 1) hasSeq1 = true;
            if (jint(g, "seq") == 2) hasSeq2 = true;
        }
        chk(hasSeq2, "续传/resume(since=1) 补发 seq=2", "got=" + std::to_string(got.size()));
        chk(!hasSeq1, "续传/resume(since=1) 不补 seq=1", "got=" + std::to_string(got.size()));
    }
}

// 缺口：缓冲太小被淘汰 ⇒ resume 回 gap 信封（前端据此转 DB 对账）
static void test_gap(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    {
        srv.configureWsBuffer(2, 4096);
        srv.publishEvent("sGap", "{\"t\":\"content\",\"sid\":\"sGap\",\"text\":\"1\"}");
        srv.publishEvent("sGap", "{\"t\":\"content\",\"sid\":\"sGap\",\"text\":\"2\"}");
        srv.publishEvent("sGap", "{\"t\":\"content\",\"sid\":\"sGap\",\"text\":\"3\"}");
        WsClient c4;
        c4.handshake(port, tokPath);
        c4.sendText(midware::ws::makeResume("sGap", 0));
        std::string p;
        //   🔴 用 waitJsonT（跳过 hello 等其它帧）：握手后第一帧是 hello，不是 gap。
        const bool got = c4.waitJsonT("gap", p, 2000);
        chk(got && jstr(p, "t") == "gap", "缺口/缓冲淘汰后 resume 回 gap 信封", p);
        srv.configureWsBuffer(2000, 2u * 1024u * 1024u);
    }
}

// 退订：unsub 后不再收到该 sid 的事件
static void test_unsubscribe(int port, const std::string& tokPath, WsClient& c1) {
    auto& srv = midware::HttpEventsServer::instance();
    {
        c1.sendText(midware::ws::makeUnsubscribe("sA"));
        // 🔴 同一连接上的帧是**有序**处理的：发一条 ping 并等到 pong ⇒ 证明 unsub 已被处理。
        //    （否则 publish 与 unsub 谁先到服务端是竞态，断言会随机翻车。）
        chk(syncWithServer(c1), "退订/服务端已按序处理完 unsub（ping 得到 pong）", "");
        srv.publishEvent("sA", "{\"t\":\"content\",\"sid\":\"sA\",\"text\":\"after-unsub\"}");
        std::string p;
        const bool got = c1.waitText(p, 700);
        chk(!got, "退订/unsub 后不再收到该 sid 的事件", p);
    }
}

// 心跳：服务端按 ws_ping_interval_sec 推应用层 {"t":"ping"}
static void test_ping(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    {
        srv.setWsPingIntervalSec(1);
        WsClient c5;
        c5.handshake(port, tokPath);
        std::string p;
        //   🔴 用 waitJsonT：握手后第一帧是 hello，不是 ping。
        const bool got = c5.waitJsonT("ping", p, 3000);
        chk(got && jstr(p, "t") == "ping", "心跳/服务端按间隔推应用层 {\"t\":\"ping\"}", p);
        srv.setWsPingIntervalSec(0);
    }
}

// 关闭：客户端发 close 帧 ⇒ 服务端回 close
static void test_close(int port, const std::string& tokPath) {
    {
        WsClient c6;
        c6.handshake(port, tokPath);
        c6.sendClose();
        std::string p;
        const bool got = c6.waitFrame(0x8, p, 2000);
        chk(got, "关闭/客户端发 close ⇒ 服务端回 close 帧", p);
    }
}

// 无订阅者：publishEvent 不崩
static void test_no_subscriber(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    {
        srv.publishEvent("nobody", "{\"t\":\"content\",\"sid\":\"nobody\",\"text\":\"x\"}");
        chk(true, "无订阅者/publishEvent 不崩", "");
    }
}

// hello 帧：握手后服务端主动告知各活跃 sid 的流快照（last / round）
static void test_hello(int port, const std::string& tokPath) {
    {
        WsClient c;
        c.handshake(port, tokPath);
        std::string p;
        const bool got = c.waitJsonT("hello", p, 2000);
        chk(got && jstr(p, "t") == "hello", "hello/握手后收到 hello 信封", p);
        chk(p.find("\"streams\"") != std::string::npos, "hello/带 streams 清单", p);
        chk(p.find("\"sA\"") != std::string::npos, "hello/活跃 sid 出现在清单里", p);
    }
}

// 会话状态广播：进程级帧 t=session_status，一次性给出「正在对话」的会话清单
static void test_session_status(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    WsClient c;
    c.handshake(port, tokPath);
    srv.broadcastFrame(midware::ws::makeSessionStatus({{"sS1", 1}, {"sS2", 1}}));
    std::string p;
    const bool got = c.waitJsonT("session_status", p, 2000);
    chk(got, "session_status/收到会话状态广播", p);
    chk(jstr(p, "t") == "session_status", "session_status/信封类型", p);
    chk(p.find("\"sessions\"") != std::string::npos, "session_status/带 sessions 清单", p);
    chk(p.find("\"sS1\"") != std::string::npos, "session_status/会话 sid 在清单里", p);
    chk(p.find("\"st\":1") != std::string::npos, "session_status/状态值 st=1（对话中）", p);
    const std::string empty = midware::ws::makeSessionStatus({});
    chk(empty == "{\"t\":\"session_status\",\"sessions\":[]}", "session_status/空清单格式", empty);
}

// 续传只补发「当前轮」：resuming/resumed 标记夹住，页面刷新后接管不被旧 finish 误判收口
static void test_resume_current_round(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    {
        srv.publishEvent("sRound", "{\"t\":\"content\",\"sid\":\"sRound\",\"text\":\"r1\"}");
        srv.publishEvent("sRound", "{\"t\":\"finish\",\"sid\":\"sRound\",\"ok\":true}");
        srv.publishEvent("sRound", "{\"t\":\"content\",\"sid\":\"sRound\",\"text\":\"r2\"}");
        WsClient c;
        c.handshake(port, tokPath);
        c.sendText(midware::ws::makeResume("sRound", 0));
        std::vector<std::string> got;
        using clk = std::chrono::steady_clock;
        const auto t0 = clk::now();
        while ((int)std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count() < 1200) {
            uint8_t op = 0;
            std::string p;
            while (c.takeFrame(op, p)) { if (op == 0x1) got.push_back(p); }
            c.readSome(100);
        }
        bool hasSeq1 = false, hasSeq2 = false, hasSeq3 = false;
        bool hasResuming = false, hasResumed = false;
        long long from = -1;
        for (const auto& g : got) {
            if (jint(g, "seq") == 1) hasSeq1 = true;
            if (jint(g, "seq") == 2) hasSeq2 = true;
            if (jint(g, "seq") == 3) hasSeq3 = true;
            if (jstr(g, "t") == "resuming") { hasResuming = true; from = jint(g, "from"); }
            if (jstr(g, "t") == "resumed") hasResumed = true;
        }
        chk(hasResuming && from == 2, "续传/补发前发 resuming（from=当前轮起点）",
            "from=" + std::to_string(from));
        chk(hasSeq3, "续传/补发当前轮的事件（seq=3）", "got=" + std::to_string(got.size()));
        chk(!hasSeq1 && !hasSeq2,
            "续传/不补发上一轮的事件（seq=1/2）⇒ 接管方不会被旧 finish 误判收口",
            "got=" + std::to_string(got.size()));
        chk(hasResumed, "续传/补发结束发 resumed 标记", "got=" + std::to_string(got.size()));
    }
}

// 同 sid 顶替：新连接订阅同一 sid ⇒ 旧连接被摘掉（页面刷新后不留僵尸连接）
static void test_takeover(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    {
        WsClient oldC;
        oldC.handshake(port, tokPath);
        oldC.sendText(midware::ws::makeSubscribe("sTake"));
        chk(syncWithServer(oldC), "顶替/旧连接订阅已生效", "");
        WsClient newC;
        newC.handshake(port, tokPath);
        newC.sendText(midware::ws::makeSubscribe("sTake"));
        chk(syncWithServer(newC), "顶替/新连接订阅已生效", "");
        srv.publishEvent("sTake", "{\"t\":\"content\",\"sid\":\"sTake\",\"text\":\"only-new\"}");
        std::string p;
        const bool gotNew = newC.waitText(p, 2000) && p.find("only-new") != std::string::npos;
        chk(gotNew, "顶替/新连接正常收到事件", p);
        std::string p2;
        const bool gotOld = oldC.waitText(p2, 800);
        chk(!gotOld, "顶替/旧连接不再收到事件（已被摘掉）", p2);
    }
}

// 空闲判死：客户端不发任何帧超过阈值 ⇒ 服务端主动关连接（半开连接不永久占资源）
static void test_idle_timeout(int port, const std::string& tokPath) {
    auto& srv = midware::HttpEventsServer::instance();
    {
        srv.setWsIdleTimeoutSec(1);
        WsClient c;
        c.handshake(port, tokPath);
        std::string hello;
        // 先吃掉 hello，之后不该再有帧
        c.waitJsonT("hello", hello, 2000);
        std::string p;
        const bool got = c.waitText(p, 3000);
        chk(!got, "判死/空闲超时后服务端关闭连接（不再有帧）", p);
        srv.setWsIdleTimeoutSec(0);
    }
}

int main() {
    auto& srv = midware::HttpEventsServer::instance();
    if (!srv.start("127.0.0.1:0")) {
        std::printf("[FAIL] HttpEventsServer.start 失败\n");
        return 1;
    }
    const int port = srv.boundPort();
    // 心跳单独测，先关掉免得干扰
    srv.setWsPingIntervalSec(0);
    const std::string tokPath = "/ws?token=" + srv.wsToken();
    WsClient c1;
    test_handshake(port, tokPath);
    test_subscribe(port, tokPath, c1);
    test_sid_isolation(port, tokPath, c1);
    test_resume(port, tokPath);
    test_gap(port, tokPath);
    test_unsubscribe(port, tokPath, c1);
    test_ping(port, tokPath);
    test_close(port, tokPath);
    test_no_subscriber(port, tokPath);
    test_hello(port, tokPath);
    test_session_status(port, tokPath);
    test_resume_current_round(port, tokPath);
    test_takeover(port, tokPath);
    test_idle_timeout(port, tokPath);

    srv.stop();
    std::printf("\nRESULT: pass=%d fail=%d\n", g_total - g_fail, g_fail);
    return g_fail;
}
