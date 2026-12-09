// midware/http_events.h —— memoc 本地事件服务器：/static（静态文件）+ /ws（WS 事件通道）
// 🔴 SSE 兜底已于 2026-10-25 整块删除；/static 只读，且必须带与 WS 同一个握手令牌。
#pragma once

#include "utils/ws/ws_frame.h"
#include "utils/ws/ws_stream.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <memory>
#include <utility>

namespace midware {

class HttpEventsServer {
public:
    static HttpEventsServer& instance();

    // bind 形如 "127.0.0.1:0"（端口 0 = OS 自动挑空闲）。成功返回 true；
    // 失败只记 error.log，不抛异常。重复调 start 是 no-op（已启动则原样返回）。
    bool start(const std::string& bind_addr);

    // 关 accept 线程 + 所有连接线程。幂等。
    // 关键点：用 shutdown(SHUT_RDWR) + closesocket 打断阻塞中的 recv，让连接线程能
    // 跳出 recv 循环；绝对不能用「等 recv 自然返回」（会卡死）。
    void stop();

    // 当前实际绑定端口（OS 分配的）；0 = 未启动/未绑定。
    int boundPort() const;

    // 当前登记的连接数（诊断口：连接用完即从 conns_ 摘掉 ⇒ 稳态应为 0）。
    // 🔴 这是「连接表泄漏」的观测口：早前 handleConnection 的早退分支只 closeConn 不摘表
    //    ⇒ 每个请求都留下一个僵尸 Conn（泄漏）。
    size_t connCount();

    // WS 握手令牌（进程级）：每次启动随机生成，前端经 event_server_info 取走后放进
    // ws:// 的 query 里 ⇒ 没有令牌的连接一律 401（防止本机任意 file:// 页面连上读会话流）。
    std::string wsToken() const;

    // WS 通道出口：写 per-sid 环形缓冲（分配 seq）⇒ 客户端可按 seq 续传；
    // 再把事件帧分发给订阅了该 sid 的 WS 连接。
    void publishEvent(const std::string& session_id, const std::string& ev_json);

    // 广播一帧给**所有**连接（进程级快照；不走 per-sid 订阅表）。
    // 例：会话状态快照（每 30 秒一次性推给全部会话列表）。
    void broadcastFrame(const std::string& frame);

    // 会话结束 ⇒ 清掉该 sid 的环形缓冲内容（释放内存）。
    // 🔴 不重置 seq 计数器（sid 可能被复用 ⇒ 序号必须继续单调，否则客户端会误判跳号）。
    void clearSessionStream(const std::string& session_id);

    // 事件通道模式：WS（主通道）/ CEF 桥（兜底）。前端用 set_event_channel 命令切换。
    enum class EventChannel { Ws = 0, Cef = 1 };
    void setEventChannel(EventChannel ch);
    EventChannel eventChannel() const;

    // WS 环形缓冲容量（条数 / 字节）；由 apps/memoc.cpp 用配置下发。
    void configureWsBuffer(size_t maxFrames, size_t maxBytes);
    // 服务端心跳间隔（秒）；0 = 不发心跳。
    void setWsPingIntervalSec(int sec);

    // 连接空闲判死阈值（秒）：超过这么久没收到**任何**客户端帧 ⇒ 判定对端已死 ⇒ 主动关。
    // 0 = 不判死。默认 90s（= 3 × 心跳间隔）。
    // 🔴 解决"客户端进程被杀但 TCP 没发 FIN"⇒ 连接 + 2 个线程永久占着。
    void setWsIdleTimeoutSec(int sec);

private:
    HttpEventsServer() = default;
    HttpEventsServer(const HttpEventsServer&) = delete;
    HttpEventsServer& operator=(const HttpEventsServer&) = delete;
    ~HttpEventsServer();

    // 平台无关的 socket 句柄（Windows 用 SOCKET=UINT_PTR，POSIX 用 int）。
    // 这里用 intptr_t 统一存；具体平台端口。
    using SocketHandle = intptr_t;

    // 一个连接的状态。queue 里放「待发送的字节」（WS 协议帧）。
    struct Conn {
        // socket 句柄：原子 + exchange 语义 ⇒ 「取出并作废」只成功一次
        //   ⇒ 连接正常结束 / 被顶替 / stop() 三条路径并发关闭也不会双重 close。
        std::atomic<intptr_t> sock{-1};
        std::string sid;     // 第一个匹配字段
        // 允许多 sid 订阅（一条连接多路复用全部会话）—— 用 set 存
        std::unordered_set<std::string> subs;
        std::deque<std::string> queue;   // 待发送的帧
        std::size_t queueBytes = 0;     // queue 的总字节（增量维护，避免每次 push 都重扫）
        long long dropped = 0;           // 因队列超软上限被丢的最旧帧数（在 mu 保护下自增；诊断用）
        std::atomic<bool> closed{false};
        // 协议级 close 回显：收到 close 帧 ⇒ 队列里那一帧必须发完再收工（客户端在等它）。
        //   🔴 与 closed 分开：closed 是「立刻停发」（被顶替/判死），这里是「发完这一帧就停」。
        std::atomic<bool> closeAfterFlush{false};
        // 最后一次收到客户端帧的时刻（epoch 毫秒）；写线程据此判死半开连接。
        std::atomic<long long> lastRecvAtMs{0};
        // 补发限流：滑动窗口的起点与已用次数（防「补发自激」把服务端拖垮）。
        std::atomic<long long> resumeWinStartMs{0};
        std::atomic<int> resumeWinCount{0};
        // 队列锁：publishEvent（外部）与连接写线程共享；保 64 字节对齐避免 false sharing
        alignas(64) std::mutex mu;
        // ---- WS 专属 ----
        std::string wsIn;               // WS 入站字节缓冲（半包在此累积）
        std::condition_variable wsCv;   // 入队时唤醒写线程
        std::thread wsWriter;           // WS 连接的一写线程（每连接一个）
    };

    // accept 线程主循环（监听 listen_sock_，每 accept 一个连接 spawn 一个线程）
    void acceptLoop();

    // 起 accept 线程（线程体走 thread_guard 护栏 ⇒ 异常不逃出、进程不崩）。
    void spawnAcceptThread();

    // 处理一个连接：读 HTTP 头 → 必须是 WebSocket 升级 → 交给 WS 通道。
    void handleConnection(std::shared_ptr<Conn> c);

    // 处理一个 WS 连接：握手 → 帧读循环 → 命令处理（sub/unsub/resume）→ 写线程。
    void handleWsConnection(std::shared_ptr<Conn> c, const std::string& headerBuf);

    // ---- WS 连接处理（拆 6 步，每个 ≤50 行）----
    bool wsHandshake(const std::shared_ptr<Conn>& c, const std::string& headerBuf);
    void wsReadLoop(const std::shared_ptr<Conn>& c);
    bool wsProcessBuffer(const std::shared_ptr<Conn>& c);
    bool wsHandleFrame(const std::shared_ptr<Conn>& c, const ws::Frame& f);
    void wsHandleCommand(const std::shared_ptr<Conn>& c, const std::string& payload);
    void wsSubscribe(const std::shared_ptr<Conn>& c, const std::string& sid);
    void wsUnsubscribe(const std::shared_ptr<Conn>& c, const std::string& sid);
    void wsResume(const std::shared_ptr<Conn>& c, const std::string& sid, long long since);
    // 补发请求超频时的降级回应：只回游标与结束标记，不补帧（客户端释放「补发中」状态并退避）。
    void wsResumeThrottled(const std::shared_ptr<Conn>& c, const std::string& sid, long long from);
    // 补发配额：滑动窗口内未超次数 ⇒ true（本次允许补发）；超了 ⇒ false（本次只回游标不补帧）。
    bool wsResumeBudget(const std::shared_ptr<Conn>& c);
    void wsWriterLoop(const std::shared_ptr<Conn>& c);
    // 连接是否已空闲超时（距上次收到客户端帧超过 idleSec 秒）。
    bool isConnIdle(const std::shared_ptr<Conn>& c, int idleSec) const;

    // 连接层子步骤：读 header / 错误响应。拆开后每个函数 ≤50 行（编码规则要求）。
    bool readHttpHeader(const std::shared_ptr<Conn>& c, std::string& buf, int timeoutSec);
    void sendErrorAndClose(const std::shared_ptr<Conn>& c,
                           int statusCode, const char* statusText, const std::string& body);

    // 静态文件端点（/static）：只读回本机文件，供前端「内置浏览器」用。
    bool handleStaticRequest(const std::shared_ptr<Conn>& c, const std::string& headerBuf);
    bool sendStaticFile(const std::shared_ptr<Conn>& c, const std::string& file_path, bool head_only);

    // 平台初始化 / 反初始化（Winsock2 vs POSIX）。
    bool platformInit();
    void platformCleanup();

    // 关闭 socket 句柄（让 recv / accept 返回 0/错误，不挂死）。
    static void closeSocket(SocketHandle s);

    // 关闭一条连接的 socket（取出即作废 ⇒ 幂等、并发安全）；closed 置 true。
    // 🔴 必须调：连接结束不 close ⇒ socket 句柄永久泄漏（每次刷新泄漏一个）。
    void closeConn(const std::shared_ptr<Conn>& c);

    // 数据发送小工具（全平台通用 send；Windows 用 ::send，POSIX 用 ::send）
    static bool sendAll(SocketHandle s, const char* data, size_t len);
    static bool sendStr(SocketHandle s, const std::string& str) {
        return sendAll(s, str.data(), str.size());
    }
    // 往连接的待发队列塞一帧（满了丢最旧的；WS 顺带唤醒写线程）。
    void enqueueFrame(const std::shared_ptr<Conn>& c, const std::string& frame);
    // 订阅了 sid 的连接快照（sid_subs_ 表）。
    std::vector<std::shared_ptr<Conn>> subscribersOf(const std::string& sid);

    // 队列软上限：帧数 / 字节数双维度，超了丢最旧的（宁可丢事件也不阻塞 run 线程）。
    static constexpr std::size_t kMaxQueueFrames = 4000;
    static constexpr std::size_t kMaxQueueBytes  = 4u * 1024u * 1024u;

    // 补发限流：同一连接在窗口内最多补发几次；超了只回游标不补帧（客户端退避 + 转 DB 对账）。
    static constexpr int kResumeMaxPerWindow = 5;
    static constexpr long long kResumeWindowMs = 2000;

    // accept 线程句柄
    std::thread accept_thread_;
    std::atomic<bool> accept_running_{false};

    // listen socket（accept 线程 / stop() 用）
    SocketHandle listen_sock_ = -1;
    std::atomic<bool> listen_open_{false};

    // 已建立的所有连接（stop 时一并 shutdown + close）。
    std::mutex conns_mu_;
    std::vector<std::shared_ptr<Conn>> conns_;
    // 已订阅的 sid → 连接集合（publishEvent 找目标用）。conns_ 列表也是权威集合，
    // 这里只为了 publishEvent 时不用遍历 conns_。
    // 维护原则：每加一个连接，遍历 subs 把 conn 加进每个 sid 的 connset；**关闭时反向摘除**
    //（见 removeConn —— 不摘的话每次刷新页面都会永久留下一个僵尸 Conn）。
    std::mutex subs_mu_;
    std::unordered_map<std::string, std::unordered_set<std::shared_ptr<Conn>>> sid_subs_;

    // 实际绑定端口（原子；stop() 后归 0）
    std::atomic<int> bound_port_{0};

    // WS 握手令牌（进程级随机串）；start() 时生成，之后只读 ⇒ 用 mutex 保护跨线程读。
    mutable std::mutex ws_token_mu_;
    std::string ws_token_;

    // platform init 标记（WSAStartup / WSACleanup 配对）
    bool platform_inited_ = false;

    // 事件通道模式（WS 主 / CEF 桥兜底）。默认 CEF：WS 要等前端**真的连上**才切，
    // 否则 WS 没起来时事件全进环形缓冲、前端一条也收不到。
    std::atomic<int> event_channel_{static_cast<int>(EventChannel::Cef)};

    // WS per-sid 环形缓冲（seq 分配 + 续传补发）。
    ws::StreamBuffer ws_stream_;

    // WS 服务端心跳间隔（秒）；0 = 不发心跳。
    std::atomic<int> ws_ping_sec_{15};

    // WS 连接空闲判死阈值（秒）；0 = 不判死。
    std::atomic<int> ws_idle_timeout_sec_{90};

    // bind_and_listen helper（static 成员 —— 需访问 private SocketHandle / closeSocket）——
    // 返回 (s, portOut)；失败 s = -1。
    static SocketHandle bind_and_listen(const std::string& host, int port, int& outPort);

    // bind_and_listen 拆 3 步的子 helper（私有 static，让拆出的子函数能访问
    // private SocketHandle / closeSocket；外部不暴露）。addr / addrLen 走 void*
    // 缓冲（http_events.h 不引入 winsock2；只有 http_events.cpp 知道 sockaddr_storage）。
    static SocketHandle createListenSocket(int family);
    static int buildSockaddrStorage(const std::string& host, int port,
                                    void* ssBuf, size_t ssBufSize, int& outFamily, size_t& outLen);
    static int bindListenAndGetPort(SocketHandle sock, const std::string& host, int port,
                                    const void* addrBuf, size_t addrLen, int& outPort);

    // stop() 拆 4 步的子 helper（私有 static）。
    static void closeListenSocket(HttpEventsServer* self);
    static void shutdownAllConns(HttpEventsServer* self);
    static void clearRegistries(HttpEventsServer* self);
    static void finalCleanup(HttpEventsServer* self);

    // 连接收尾：从 sid_subs_ / conns_ 两处摘掉这条连接。
    // 🔴 必须调：sid_subs_ 存的是 shared_ptr，不摘 ⇒ 连接关了也不析构 ⇒ 每次刷新页面
    //    都在表里永久留下一个僵尸 Conn（还带着 socket 句柄和待发队列）。
    void removeConn(const std::shared_ptr<Conn>& c);

    // 连接表守卫：析构时把这条连接从 conns_ / sid_subs_ 两处摘掉。
    // 🔴 为什么必须 RAII：连接进表（accept 里 push）与出表（removeConn）必须成对；
    //    早前 handleConnection 的三条早退分支只 closeConn 不摘表
    //    ⇒ 每次坏请求都在 conns_ 里永久留下一个僵尸 Conn（泄漏）。
    class ScopedConn {
    public:
        ScopedConn(HttpEventsServer* self, std::shared_ptr<Conn> c)
            : self_(self), conn_(std::move(c)) {}
        ScopedConn(ScopedConn&& other) noexcept
            : self_(other.self_), conn_(std::move(other.conn_)) {
            other.self_ = nullptr;
        }
        ScopedConn(const ScopedConn&) = delete;
        ScopedConn& operator=(const ScopedConn&) = delete;
        ~ScopedConn() {
            if (self_ && conn_) self_->removeConn(conn_);
        }

    private:
        HttpEventsServer* self_ = nullptr;
        std::shared_ptr<Conn> conn_;
    };
};

} // namespace midware