// midware/http_events_ws.cpp —— WS 事件通道（/ws）：握手 + 帧读循环 + 订阅/续传命令
#include "http_events_platform.h"

#include "http_events.h"

#include "http_origin.h"

#include "utils/ws/ws_frame.h"
#include "utils/ws/ws_handshake.h"
#include "utils/ws/ws_protocol.h"
#include "utils/ws/ws_stream.h"
#include "utils/support/thread_guard.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace midware {

namespace {

// 从 JSON 里取整数字段（midware::JsonGet 只处理字符串值）。
long long jsonInt(const std::string& j, const std::string& key) {
    std::string k = "\"" + key + "\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return 0;
    p += k.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == ':' || j[p] == '\t')) ++p;
    if (p >= j.size()) return 0;
    return atoll(j.c_str() + p);
}

// 当前时刻（epoch 毫秒）—— 判半开连接用。
long long nowEpochMs() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

}  // anonymous

// ==================== 握手 ====================

// WS 握手：校验 method / path / version / origin，通过后回 101。
bool HttpEventsServer::wsHandshake(const std::shared_ptr<Conn>& c, const std::string& headerBuf) {
    ws::HandshakeRequest req;
    std::string err;
    if (!ws::parseHandshakeRequest(headerBuf, req, err)) {
        sendErrorAndClose(c, 400, "Bad Request", "400 Bad Request: " + err + "\n");
        return false;
    }
    if (req.method != "GET") {
        sendErrorAndClose(c, 405, "Method Not Allowed", "405 Method Not Allowed (WS only accepts GET)\n");
        return false;
    }
    if (req.path != "/ws") {
        sendErrorAndClose(c, 404, "Not Found", "404 Not Found (WS endpoint is /ws)\n");
        return false;
    }
    if (req.secWebSocketVersion != "13") {
        sendErrorAndClose(c, 426, "Upgrade Required", "426 Upgrade Required (Sec-WebSocket-Version: 13)\n");
        return false;
    }
    // 握手令牌：WS 通道默认开着 ⇒ 本机任意 file:// 页面都能扫到端口。
    // 用进程级 token 当能力凭证（前端经 event_server_info 拿到）。
    std::string token;
    if (!midware::queryParam(req.query, "token", token) || token != wsToken()) {
        sendErrorAndClose(c, 401, "Unauthorized", "401 Unauthorized (invalid handshake token)\n");
        return false;
    }
    if (!midware::originAllowed(req.origin, boundPort())) {
        sendErrorAndClose(c, 403, "Forbidden", "403 Forbidden (Origin rejected)\n");
        return false;
    }
    const std::string resp = ws::buildHandshakeResponse(ws::computeAcceptKey(req.secWebSocketKey));
    const SocketHandle sock = c->sock.load(std::memory_order_acquire);
    if (sock < 0 || !sendAll(sock, resp.data(), resp.size())) {
        midware::Log("[ws] handshake send failed");
        return false;
    }
    midware::Log("[ws] handshake ok origin=%s", req.origin.c_str());
    return true;
}

// ==================== 读循环 ====================

// 读循环：select 等可读 → recv → 解析帧。返回时连接已失效或被关闭。
void HttpEventsServer::wsReadLoop(const std::shared_ptr<Conn>& c) {
    char chunk[4096];
    // 记录收包时刻：写线程据此判死"客户端已死但 TCP 没 FIN"的半开连接。
    c->lastRecvAtMs.store(nowEpochMs(), std::memory_order_release);
    while (!c->closed.load(std::memory_order_acquire)) {
        const SocketHandle sock = c->sock.load(std::memory_order_acquire);
        if (sock < 0) break;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET((int)sock, &rfds);
        timeval tv{1, 0};
        int rc = ::select((int)sock + 1, &rfds, nullptr, nullptr, &tv);
        if (rc < 0) {
#ifdef _WIN32
            if (WSAGetLastError() == WSAEINTR) continue;
#else
            if (errno == EINTR) continue;
#endif
            break;
        }
        if (rc == 0) continue;
#ifdef _WIN32
        int n = ::recv((SOCKET)sock, chunk, sizeof(chunk), 0);
        if (n == SOCKET_ERROR || n == 0) break;
#else
        ssize_t n = ::recv((int)sock, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
#endif
        c->lastRecvAtMs.store(nowEpochMs(), std::memory_order_release);
        c->wsIn.append(chunk, (size_t)n);
        if (!wsProcessBuffer(c)) break;
    }
}

// 从入站缓冲里逐帧解析：数据不够就留着等下次；协议错误或 close 帧返回 false。
bool HttpEventsServer::wsProcessBuffer(const std::shared_ptr<Conn>& c) {
    while (!c->wsIn.empty()) {
        ws::Frame f;
        size_t consumed = 0;
        std::string err;
        if (!ws::parseFrame(c->wsIn.data(), c->wsIn.size(), f, consumed, err)) {
            if (!err.empty()) {
                midware::Log("[ws] frame parse error: %s", err.c_str());
                return false;
            }
            // 半包：等更多字节。
            return true;
        }
        c->wsIn.erase(0, consumed);
        if (!wsHandleFrame(c, f)) return false;
    }
    return true;
}

// 单帧处理：控制帧回声；数据帧走命令分发。收到 close ⇒ 返回 false 让读循环退出。
bool HttpEventsServer::wsHandleFrame(const std::shared_ptr<Conn>& c, const ws::Frame& f) {
    switch (f.op) {
        case ws::Opcode::Close:
            enqueueFrame(c, ws::encodeFrame(ws::Opcode::Close, f.payload));
            // 关闭回显必须发出去 ⇒ 标记「发完这一帧再收工」（否则写线程的关闭优先会把它吞掉）。
            c->closeAfterFlush.store(true, std::memory_order_release);
            return false;
        case ws::Opcode::Ping:
            enqueueFrame(c, ws::encodeFrame(ws::Opcode::Pong, f.payload));
            return true;
        case ws::Opcode::Pong:
            return true;
        case ws::Opcode::Text:
        case ws::Opcode::Binary:
            wsHandleCommand(c, f.payload);
            return true;
        default:
            return true;
    }
}

// ==================== 命令处理 ====================

// 客户端命令：sub / unsub / resume / ping。
void HttpEventsServer::wsHandleCommand(const std::shared_ptr<Conn>& c, const std::string& payload) {
    const std::string t = ws::envelopeType(payload);
    if (t == ws::kEnvPing) {
        enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, ws::makePong()));
        return;
    }
    const std::string sid = midware::JsonGet(payload, "sid");
    if (sid.empty()) return;
    if (t == ws::kEnvSubscribe) {
        wsSubscribe(c, sid);
        return;
    }
    if (t == ws::kEnvUnsubscribe) {
        wsUnsubscribe(c, sid);
        return;
    }
    if (t == ws::kEnvResume) {
        wsSubscribe(c, sid);
        wsResume(c, sid, jsonInt(payload, "since"));
        return;
    }
}

void HttpEventsServer::wsSubscribe(const std::shared_ptr<Conn>& c, const std::string& sid) {
    // 订阅 sid：写进连接自己的 subs 与全库的 sid_subs_。
    // 🔴 **顶替**：同 sid 上的其它连接一律摘掉 ⇒ 保证"一个 sid 只有一条活连接"。
    //    场景：页面 F5 刷新时旧连接可能还没被服务端察觉断开（浏览器发 FIN 有延迟，
    //    半开连接更是永远不断）⇒ 新旧两条连接并存 ⇒ 事件被重复投递、白占 2 个线程。
    //    安全性：sid 由前端生成且带 "<window_id>_" 前缀 ⇒ 跨窗口不会撞同一 sid。
    {
        std::lock_guard<std::mutex> g(c->mu);
        c->subs.insert(sid);
        if (c->sid.empty()) c->sid = sid;
    }
    std::lock_guard<std::mutex> g(subs_mu_);
    auto& set = sid_subs_[sid];
    // 顶替：把同 sid 上的其它连接摘掉。先收集再删（unordered_set 边遍历边 erase 会失效迭代器）。
    std::vector<std::shared_ptr<Conn>> stale;
    for (const auto& other : set) {
        if (other != c) stale.push_back(other);
    }
    for (const auto& other : stale) {
        set.erase(other);
        // 标记关闭 ⇒ 它的写线程/读循环立刻收工（Conn 仍被 conns_ 持有 ⇒ 不会提前析构）。
        other->closed.store(true, std::memory_order_release);
        other->wsCv.notify_all();
    }
    set.insert(c);
}

// 取消订阅 sid：从两处都摘掉。
void HttpEventsServer::wsUnsubscribe(const std::shared_ptr<Conn>& c, const std::string& sid) {
    {
        std::lock_guard<std::mutex> g(c->mu);
        c->subs.erase(sid);
    }
    std::lock_guard<std::mutex> g(subs_mu_);
    auto it = sid_subs_.find(sid);
    if (it == sid_subs_.end()) return;
    it->second.erase(c);
    if (it->second.empty()) sid_subs_.erase(it);
}

void HttpEventsServer::wsResume(const std::shared_ptr<Conn>& c, const std::string& sid, long long since) {
    // 续传：把环形缓冲里 seq > since 的帧补发；中间有淘汰缺口 ⇒ 先发 gap 让客户端转 DB 对账。
    // 🔴 **只补发「当前轮」**：since 比当前轮起点还早 ⇒ 截到轮起点。
    //    客户端接管一个在跑的会话时（页面刷新后）要的是**本轮正文**；
    //    若把更早轮次的帧也补回来，那些轮次的 finish 会被误当成本轮的收口
    //    ⇒ 刚接管的流立刻被判「已结束」⇒ 正文停在半截。
    ws::ResumeResult r;
    const long long round = ws_stream_.roundBase(sid);
    const long long want = (since > round) ? since : round;
    if (!wsResumeBudget(c)) { wsResumeThrottled(c, sid, want); return; }
    const bool known = ws_stream_.resume(sid, want, r);
    if (known && r.droppedBefore > 0) {
        const long long first = ws_stream_.firstSeq(sid);
        const long long to = (first > 0) ? (first - 1) : r.droppedBefore;
        enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, ws::makeGap(sid, r.droppedBefore, to)));
    }
    // 🔴 游标落点必须落在「缓冲真能补到的第一帧」前面 ⇒ 否则客户端永远差一格 ⇒ 补发自激。
    const long long firstFrame = r.frames.empty() ? 0 : r.frames.front().seq;
    const long long from = ws::ResumeStartSeq(want, firstFrame);
    long long to = from;
    // 补发开始标记：客户端在此把游标重置到 from ⇒ 补发来的帧按新事件处理（不被幂等检查丢掉）。
    enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, ws::makeResuming(sid, from)));
    for (const auto& item : r.frames) {
        const std::string env = ws::makeEvent(sid, item.seq, item.payload);
        enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, env));
        to = item.seq;
    }
    // 补发结束标记：客户端据此把「补发模式」关掉，之后的帧走实时派发。
    // 🔴 一定要发：sid 从没 publish 过（known=false）时客户端也在等这个标记。
    enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, ws::makeResumed(sid, to)));
    midware::Log("[ws] resume sid=%s since=%lld round=%lld frames=%zu gap=%lld",
                 sid.c_str(), since, round, r.frames.size(), r.droppedBefore);
}

// 补发请求超频：本次不补帧，只回游标与结束标记（客户端据此释放「补发中」状态并退避重试）。
void HttpEventsServer::wsResumeThrottled(const std::shared_ptr<Conn>& c,
                                         const std::string& sid, long long from) {
    enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, ws::makeResuming(sid, from)));
    enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text, ws::makeResumed(sid, from)));
    midware::Log("[ws] resume throttled sid=%s from=%lld", sid.c_str(), from);
}

// 补发配额：滑动窗口（kResumeWindowMs）内最多 kResumeMaxPerWindow 次；超了返回 false。
bool HttpEventsServer::wsResumeBudget(const std::shared_ptr<Conn>& c) {
    const long long now = nowEpochMs();
    const long long start = c->resumeWinStartMs.load(std::memory_order_relaxed);
    const int count = c->resumeWinCount.load(std::memory_order_relaxed);
    if (now - start > kResumeWindowMs) {
        c->resumeWinStartMs.store(now, std::memory_order_relaxed);
        c->resumeWinCount.store(1, std::memory_order_relaxed);
        return true;
    }
    if (count >= kResumeMaxPerWindow) return false;
    c->resumeWinCount.store(count + 1, std::memory_order_relaxed);
    return true;
}

// ==================== 写线程 ====================

void HttpEventsServer::wsWriterLoop(const std::shared_ptr<Conn>& c) {
    // 写线程：从待发队列取帧发送；空闲时按间隔发 ping 当心跳（客户端据此判活）。
    // 🔴 顺带做**空闲判死**：超过 ws_idle_timeout_sec_ 没收到任何客户端帧
    //    ⇒ 判定对端已死（进程被杀 / 网络黑洞，TCP 没 FIN）⇒ 主动关连接。
    //    不做的话：半开连接 + 它那两个线程 + socket 句柄会永久占着。
    const int pingSec = ws_ping_sec_.load(std::memory_order_acquire);
    const int idleSec = ws_idle_timeout_sec_.load(std::memory_order_acquire);
    time_t lastPing = time(nullptr);
    for (;;) {
        std::string frame;
        {
            std::unique_lock<std::mutex> lk(c->mu);
            c->wsCv.wait_for(lk, std::chrono::milliseconds(200), [&] {
                return !c->queue.empty() || c->closed.load(std::memory_order_acquire);
            });
            const bool closing = c->closed.load(std::memory_order_acquire);
            // 关闭优先：队列不再往外发（被顶替 / 判死的连接立刻收工，不白占线程）。
            //   例外：协议级 close 回显（closeAfterFlush）要把队列里那一帧发完 —— 客户端在等它。
            if (closing && !c->closeAfterFlush.load(std::memory_order_acquire)) break;
            // 空闲判死放在取帧**之前**：否则别的 sid 的事件把队列填满时，
            // 这条死连接永远轮不到判死分支 ⇒ 半开连接会一直占着线程。
            if (idleSec > 0 && isConnIdle(c, idleSec)) {
                midware::Log("[ws] idle timeout (%ds) ⇒ 关闭连接 sid=%s",
                             idleSec, c->sid.c_str());
                break;
            }
            if (!c->queue.empty()) {
                frame = c->queue.front();
                c->queue.pop_front();
                c->queueBytes -= frame.size();
            } else if (closing) {
                // 已关闭且队列已排空 ⇒ 收工
                break;
            } else if (pingSec > 0 && time(nullptr) - lastPing >= pingSec) {
                // 🔴 用**应用层** ping（{"t":"ping"}）而不是协议级 Ping：
                //    浏览器会自动回协议级 pong，JS 层根本收不到 ⇒ 前端没法拿它判活。
                //    应用层 ping 前端看得见（收到即回 {"t":"pong"}）⇒ 看门狗有依据。
                frame = ws::encodeFrame(ws::Opcode::Text, ws::makePing());
                lastPing = time(nullptr);
            } else {
                continue;
            }
        }
        const SocketHandle sock = c->sock.load(std::memory_order_acquire);
        if (sock < 0 || !sendAll(sock, frame.data(), frame.size())) {
            c->closed.store(true, std::memory_order_release);
            break;
        }
    }
}

// 连接是否已空闲超时（距上次收到客户端帧超过 idleSec 秒）。
bool HttpEventsServer::isConnIdle(const std::shared_ptr<Conn>& c, int idleSec) const {
    const long long last = c->lastRecvAtMs.load(std::memory_order_acquire);
    // 还没收到过任何帧（刚连上）⇒ 不判死
    if (last <= 0) return false;
    const long long idleMs = nowEpochMs() - last;
    return idleMs > (long long)idleSec * 1000;
}

// ==================== 连接编排 ====================

// WS 连接全流程：握手 → 推 hello → 起写线程 → 读循环 → 收尾（关 socket）。
// 🔴 连接表的出表不在这里：handleConnection 的 ScopedConn 守卫负责（作用域退出即摘表）。
void HttpEventsServer::handleWsConnection(std::shared_ptr<Conn> c, const std::string& headerBuf) {
    if (!wsHandshake(c, headerBuf)) {
        closeConn(c);
        return;
    }
    // 🔴 写线程异常必须兜住 ⇒ 逃出去就是 std::terminate ⇒ 整个 memoc 进程崩。
    c->wsWriter = std::thread([this, c] {
        memoc::util::thread_guard::Context gctx;
        gctx.module = "ws_writer";
        memoc::util::thread_guard::run(gctx, [this, c] { wsWriterLoop(c); },
            [](const std::string& module, const std::string& what) {
                WriteErrorLog("[%s] WS 写线程异常已兜住（进程未崩）: %s",
                              module.c_str(), what.c_str());
            });
    });
    // 🔴 握手后**主动**推 hello：客户端据此拿到「各活跃 sid 的最后 seq」
    //    （续传游标的真源在服务端 ⇒ 页面刷新不丢）＋「该订阅哪些 sid」
    //    （后台正在跑的会话也订阅上 ⇒ 切过去时流式内容连续）。
    enqueueFrame(c, ws::encodeFrame(ws::Opcode::Text,
                                     ws::makeHello(ws_stream_.activeSeqSnapshot())));
    wsReadLoop(c);
    c->closed.store(true, std::memory_order_release);
    c->wsCv.notify_all();
    if (c->wsWriter.joinable()) c->wsWriter.join();
    // 🔴 不关 ⇒ socket 句柄永久泄漏（每次刷新漏一个）；摘表由 handleConnection 的守卫负责。
    closeConn(c);
    midware::Log("[ws] conn closed sid=%s", c->sid.c_str());
}

}  // namespace midware
