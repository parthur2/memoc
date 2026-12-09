// midware/chat/session_status_watch.h —— 会话对话状态巡检 + 周期 WS 批量推送
// 真源 = 进程内运行态（Agent 注册表的 Session::isRunning）；库里的 conversationlist.status 只是快照。
#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace midware {

// 正在对话的会话（业务 conversation_id 列表）。
using RunningSessionList = std::vector<std::string>;

// 会话对话状态（conversationlist.status；原始定义见 session_lifecycle.h）。
//   0 = suspended（挂起，没在对话）｜1 = active（对话中）｜2 = closed（已收口）
constexpr int kConvStatusSuspended = 0;
constexpr int kConvStatusActive = 1;
constexpr int kConvStatusClosed = 2;

// 采集真源：当前**正在对话**的会话（按 midware 会话注册表逐个问 Agent）。
RunningSessionList collectRunningSessions();

// 按真源重置库里的陈旧状态：真源在跑 ⇒ 写 1；不在跑但库里还留着 1 ⇒ 陈旧 ⇒ 归 2。
// 返回本次改写的行数。
int reconcileSessionStatus(const RunningSessionList& running);

// 回收**僵尸子 Agent**（用户 2026-11-01 要求）：subagentlist.runstatus=1（运行中）但
// 进程内注册表里**没有**这个 subid ⇒ 上个进程崩在跑的过程中留下的僵尸行。
// 真根因：subagentlist 的状态只由子 Agent 线程收口时写，进程崩了 ⇒ 永远停在 1。
// 处置：runstatus 改 3（失败）+ 写 errordata（原因 + 模块 + 定位 ID）⇒ 错误可查、不再卡「进行中」。
// 返回本次回收的行数。
int reconcileZombieSubAgents();

// 一次性广播会话状态（进程级 WS 帧 t=session_status，只列正在对话的会话）。
void broadcastSessionStatus(const RunningSessionList& running);

// 会话状态巡检线程：周期性跑「采集真源 → 重置陈旧 → 广播」。
class SessionStatusWatch {
public:
    static SessionStatusWatch& instance();

    // 启巡检线程（幂等）。interval_sec = 巡检间隔秒数（<=0 用默认 30）。
    void start(int interval_sec = 30);

    // 停巡检线程（幂等；join 后返回）。
    void stop();

    // 立刻跑一次巡检（启动时先跑一次 ⇒ 清掉上次进程留下的陈旧 status=1）。
    void tick();

private:
    SessionStatusWatch() = default;
    SessionStatusWatch(const SessionStatusWatch&) = delete;
    SessionStatusWatch& operator=(const SessionStatusWatch&) = delete;

    void runLoop();

    std::thread th_;
    std::atomic<bool> running_{false};
    std::mutex mu_;
    std::condition_variable cv_;
    int interval_sec_ = 30;
};

}  // namespace midware
