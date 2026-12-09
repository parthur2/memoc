// product/subagent/sub_agent_registry.h —— 在飞子 Agent 注册表(状态/取消/等待)
// 注册表是**进程级**的:子 Agent 跑在独立线程里,父会话要能按 sid 找到并级联取消它们。
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace agent::product::subagent {

// 取消原因（决定收口时写进 subagentlist.errormsg 的文案）。
// 🔴 为什么必须区分：**超时看门狗**与**父会话中断**都是「取消」，
//    但含义完全不同 —— 统一写成「父会话中断」会让模型/用户误判成
//    「父会话出了问题」（2026-10-28 真 LLM 实测：agent_resume 跑满
//    timeout_sec=900 被看门狗掐断，errormsg 却写「父会话中断」，
//    模型据此得出「父会话侧的问题导致它被再次中断」的**错误结论**）。
enum SubAgentCancelReason {
    kCancelNone      = 0,
    kCancelByParent  = 1,   // 父会话中断（级联取消）
    kCancelByTimeout = 2,   // 超时看门狗到点（timeout_sec）
    kCancelByRequest = 3,   // 调度侧显式请求取消（agent_cancel 工具）
};

// 一个在飞子 Agent 的运行时状态(注册表一行)。
struct SubAgentEntry {
    long long   subid = 0;             // 子 Agent 标识(subagentlist.subid)
    std::string parent_sid;            // 父会话 sid(级联取消按它分组)
    std::string child_sid;             // 子会话 sid(<父sid>#sub<subid>)
    std::string title;                 // 任务标题
    std::string status = "running";    // 状态词(running / done / failed / interrupted)
    bool        cancel_requested = false;  // 取消标志(访问都在注册表锁内)
    int         cancel_reason = kCancelNone;  // 取消原因(见 SubAgentCancelReason)
    // 取消钩子:把取消动作转给子会话(由 runner 填)。
    // 🔴 调用时持有注册表锁 ⇒ 子会话在注销前不会被销毁(生命周期安全)。
    std::function<void()> cancel_hook;
};

// 在飞子 Agent 注册表(单例):登记/注销/查状态/统计在飞数/级联取消/等待。
class SubAgentRegistry {
public:
    static SubAgentRegistry& instance();

    // 登记一个在飞子 Agent(同 subid 覆盖)。
    // 参数:entry = 子 Agent 的运行时状态(至少要填 subid / parent_sid / child_sid)。
    void registerAgent(const SubAgentEntry& entry);
    // 预留一个并发名额(agent_spawn 在起线程**之前**调)。
    // 🔴 为什么要有「预留」：只查 runningCount 再起线程 ⇒ 线程还没跑到 registerAgent 时
    //    计数仍是 0 ⇒ 连续 spawn 多个会全部通过上限检查 ⇒ 上限形同虚设。
    //    语义：占位 +1（真实 registerAgent 时不重复加）。
    // 🔴 上限判定**必须在这一步做**（检查与占位在同一把锁内）⇒ 两次并发 spawn 不会同时放行。
    // 参数:subid = 即将起的子 Agent 标识；parent_sid = 父会话 sid；limit = 并发上限。
    //        返回 false = 名额已满(调用方不要再起线程；此时**没有**占位,无需释放)。
    bool reserveSlot(long long subid, const std::string& parent_sid, int limit);
    // 注销(子 Agent 收口时调)并唤醒等待者。
    // 参数:subid = 子 Agent 标识。
    void unregisterAgent(long long subid);
    // 取状态词;不在飞 ⇒ 空串。
    // 参数:subid = 子 Agent 标识。
    std::string statusOf(long long subid) const;
    // 在飞数量(并发上限判定用)。
    int runningCount() const;
    // 某父会话下的在飞 subid 列表(按 subid 升序)。
    // 🔴 含「已预留未登记」的(agent_spawn 起线程到 registerAgent 之间有窗口期)——
    //    漏了它 ⇒ agent_wait 不传 subids 时目标集合为空 ⇒ 直接空返回。
    // 参数:parent_sid = 父会话 sid。
    std::vector<long long> runningByParent(const std::string& parent_sid) const;
    // 某父会话下的在飞条目(含标题与状态;供 prompt 的 {subagent_block} 渲染)。
    // 参数:parent_sid = 父会话 sid。
    std::vector<SubAgentEntry> runningEntriesByParent(const std::string& parent_sid) const;
    // 请求取消单个子 Agent;不在飞 ⇒ false。
    // 参数:subid = 子 Agent 标识;reason = 取消原因(默认按父会话中断处理)。
    bool requestCancel(long long subid, int reason = kCancelByParent);
    // 是否已被请求取消(收口时据此判「已中断」而非「失败」)。
    // 参数:subid = 子 Agent 标识。
    bool isCancelRequested(long long subid) const;
    // 取取消原因(不在飞或没被取消 ⇒ kCancelNone)。
    // 参数:subid = 子 Agent 标识。
    int cancelReason(long long subid) const;
    // 按父 sid 级联取消在飞子 Agent;返回被取消的数量。
    // 参数:parent_sid = 父会话 sid。
    int cancelByParent(const std::string& parent_sid);
    // 等待子 Agent 到达终态(离开注册表即终态)。
    // 参数:subids = 等待的子 Agent；wait_any = true 任一终态即返回 / false 全部终态才返回；
    //       timeout_sec = 超时秒数(<=0 = 不限时)。返回 true = 条件已满足。
    bool waitFor(const std::vector<long long>& subids, bool wait_any, int timeout_sec);

    // ---- 并行起的后台线程(agent_spawn 用)----
    // 登记一个后台线程;subid = 它负责的子 Agent；done = 线程结束标志。
    // 参数:subid = 子 Agent 标识；done = 共享结束标志；worker = 后台线程。
    void addSpawnTask(long long subid, std::shared_ptr<std::atomic<bool>> done, std::thread worker);
    // 回收已结束的后台线程(join);返回回收数量。
    int reapSpawnedThreads();
    // 取消并等待所有在飞子 Agent 与后台线程(进程退出/会话收口时调)。
    void shutdownAll();

private:
    SubAgentRegistry() = default;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::map<long long, SubAgentEntry> agents_;
    // 已预留但还没登记的 subid(agent_spawn 起线程前的名额占位)→ 父 sid。
    // 🔴 必须记 parent_sid：否则 runningByParent 认不出「刚 spawn、线程还没登记」的子 Agent。
    std::map<long long, std::string> reserved_;
    struct SpawnTask {
        long long subid = 0;
        std::shared_ptr<std::atomic<bool>> done;
        std::thread worker;
    };
    std::vector<SpawnTask> spawned_;
};

// 供 midware 在父会话中断时调用:级联取消该父会话下所有在飞子 Agent。
// 参数:parent_sid = 父会话 sid。返回被取消的子 Agent 数量。
int cancelSubAgentsOf(const std::string& parent_sid);

// 进程退出/会话收口时调用:取消并等待所有在飞子 Agent 与后台线程。
void shutdownSubAgents();

}  // namespace agent::product::subagent
