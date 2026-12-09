// queue_pump.cpp —— 会话消息队列的后端消费者：run 收口后自动续跑下一轮。
// 队列调度归后端：取哪条、什么时候起、起几轮全在这里决定；前端只负责入队与显示。
#include "queue_pump.h"
#include "chat_round_launcher.h"

#include "../_util/midware_internal.h"
#include "../config/agent_config.h"
#include "../config/session_store.h"

#include "../../agent/product/agent.h"
#include "../../agent/product/session/session.h"

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace midware {

namespace {

// 后端自动续跑用的 reqId：前端 reqId 从 1 起 ⇒ 用 -1 永不与前端的 pending 撞号。
constexpr int kBackendReqId = -1;

// 连续看到同一个队首行的次数上限：说明「队列行删不掉」⇒ 停手 + 报错，
// 否则每轮收口都会再起一轮同样的 ⇒ 无限循环烧 LLM。
constexpr int kMaxSameHeadRounds = 2;

// 队列泵的全局串行锁：前端兜底触发与后端自动续跑可能同时发生 ⇒ 必须串行，
// 否则两边的 busy 预检都会放行 ⇒ 同一个队首被起两轮。
std::mutex g_pump_mu;

// per-session 连续消费同一条的计数：sid -> {队首行 id, 连续次数}。
struct PumpState {
    long long last_head_id = 0;
    int same_head_count = 0;
};
std::map<std::string, PumpState> g_pump_state;

// 取队首普通项 + 全部插入项。priority_id > 0 ⇒ 该行优先当队首（用户「停止&插入」指定）。
// 返回 false = 没有普通项（不起轮：插入项要等下一轮才有地方并入）。
bool TakeQueueHead(const std::shared_ptr<SessionEntry>& entry, long long priority_id,
                   std::string* content, std::vector<long long>* ids,
                   std::string* inserts) {
    if (!entry || entry->db_project_id < 0 || entry->db_session_id <= 0) return false;
    std::string err;
    const auto rows = session_store::listQueueItems(entry->db_project_id,
                                                     entry->db_session_id, &err);
    if (!err.empty()) {
        WriteErrorLog("queue_pump: 读队列失败 sid=%s : %s",
                      entry->session_id.c_str(), err.c_str());
        return false;
    }
    const session_store::QueueItem* fifo = nullptr;
    const session_store::QueueItem* head = nullptr;
    for (const auto& r : rows) {
        // 🔴 priority 匹配必须在「跳过插入项」**之前**：用户点名的可能正是插入项
        //    （先点「插入」再点「停止&插入」）⇒ 放在 continue 之后就永远选不中
        //    ⇒ 点了没反应（现场：队列里那条 msgflag=1，「停止&插入」完全无效）。
        if (priority_id > 0 && r.id == priority_id) {
            head = &r;
            break;
        }
        if (r.msgflag == 1) continue;
        if (!fifo) fifo = &r;
    }
    if (!head) head = fifo;
    if (!head) return false;
    content->assign(head->message);
    ids->clear();
    ids->push_back(head->id);
    inserts->clear();
    for (const auto& r : rows) {
        // 队首自己不当插入项（它已经当正文了）⇒ 点名的那条不会被重复并进去。
        if (r.id == head->id) continue;
        if (r.msgflag != 1) continue;
        ids->push_back(r.id);
        if (!inserts->empty()) inserts->append("\n");
        inserts->append(r.message);
    }
    return true;
}

// 会话在跑 ⇒ 不起（队列行留着，等这一轮收口再来）。
// 🔴 判据含 midware 级 round_active：它与「起轮决定」同步 ⇒ 不会出现
//    「决定起轮了但 agent 线程还没置位」的窗口（那个窗口会把同一个队首起两轮）。
bool SessionBusy(const std::shared_ptr<SessionEntry>& entry) {
    if (entry->round_active.load(std::memory_order_acquire)) return true;
    auto* session = agent::product::Agent::instance().getSession(entry->registry_sid);
    return session != nullptr && session->isRunning();
}

// 连续消费同一个队首行 ⇒ 上一次删行没成功 ⇒ 停手（不烧更多轮）。
bool AllowSameHead(const std::string& sid, long long head_id) {
    PumpState& st = g_pump_state[sid];
    if (head_id > 0 && st.last_head_id == head_id) {
        st.same_head_count += 1;
        if (st.same_head_count >= kMaxSameHeadRounds) {
            WriteErrorLog("queue_pump: 队首行删不掉（连续 %d 次消费同一条 id=%lld）sid=%s ⇒ 停手",
                          st.same_head_count, head_id, sid.c_str());
            return false;
        }
        return true;
    }
    st.last_head_id = head_id;
    st.same_head_count = 1;
    return true;
}

// 起一轮：把队首内容与插入项写进 entry 的本轮槽位，再走公共起轮路径。
bool StartRoundFromQueue(const std::shared_ptr<SessionEntry>& entry,
                         const std::string& content, const std::vector<long long>& ids,
                         const std::string& inserts) {
    entry->queue_ids = ids;
    entry->insert_msg = inserts;
    std::string outResult;
    const bool started = LaunchChatRound(entry, AgentConfig::instance(), entry->last_frame,
                                         content, kBackendReqId, outResult);
    if (started) return true;
    entry->queue_ids.clear();
    entry->insert_msg.clear();
    WriteErrorLog("queue_pump: 起轮失败 sid=%s : %s",
                  entry->session_id.c_str(), outResult.c_str());
    return false;
}

// 队列泵的核心（**调用方必须已持有 g_pump_mu**）。
PumpOutcome PumpLocked(const std::shared_ptr<SessionEntry>& entry, long long priority_id) {
    PumpOutcome out;
    if (!entry) return out;
    // 用户点名要跑某一条（「停止&插入」）⇒ 明确指令优先，不受失败闸门拦截。
    const bool user_picked = priority_id > 0;
    if (user_picked) entry->priority_queue_id = priority_id;
    // 会话在跑 ⇒ 不起（队列行留着，等这一轮收口再来）。
    // 🔴 这里**保留** priority_queue_id：收口后 PumpQueueAfterRound 要用它点名跑那一条。
    if (SessionBusy(entry)) {
        out.running = true;
        return out;
    }
    std::string content;
    std::string inserts;
    std::vector<long long> ids;
    if (!TakeQueueHead(entry, entry->priority_queue_id, &content, &ids, &inserts)) {
        // 🔴 选不中（队列里没有可跑的行 / 点名的行已失效）⇒ 清掉陈旧 priority：
        //    否则它会被**下一次**任意一轮收口捡起来 ⇒ 起一条用户早已放弃的消息。
        entry->priority_queue_id = 0;
        return out;
    }
    // 🔴 上次收口是失败（LLM 调用失败等）⇒ 当前任务**没做完** ⇒ 排队消息不许抢占。
    //    闸门放在这里（后端唯一决策口）⇒ 自动续跑与前端兜底 queue_pump 都受管。
    //    放在「取到队首」之后 ⇒ 队列里没东西时不会白写一条日志。
    if (!user_picked && entry->last_run_failed.load(std::memory_order_acquire)) {
        WriteErrorLog("queue_pump: 上次收口是失败 ⇒ 排队消息继续排队（任务没做完）sid=%s",
                      entry->session_id.c_str());
        entry->priority_queue_id = 0;
        return out;
    }
    if (!AllowSameHead(entry->session_id, ids.front())) {
        entry->priority_queue_id = 0;
        return out;
    }
    out.started = StartRoundFromQueue(entry, content, ids, inserts);
    out.running = out.started;
    // 🔴 起轮与否都清 priority：起轮成功 ⇒ 点名那条已被 removeConsumedQueueItems 删掉；
    //    起轮失败 ⇒ 点名作废（留着会被下一轮收口捡起来 ⇒ 起一条用户放弃的消息）。
    entry->priority_queue_id = 0;
    return out;
}

}  // namespace

PumpOutcome PumpQueueNow(const std::string& session_id, long long priority_id) {
    auto entry = SessionRegistry::instance().getSession(session_id);
    if (!entry) return PumpOutcome();
    std::lock_guard<std::mutex> lk(g_pump_mu);
    return PumpLocked(entry, priority_id);
}

void PumpQueueAfterRound(const std::shared_ptr<SessionEntry>& entry) {
    if (!entry) return;
    std::lock_guard<std::mutex> lk(g_pump_mu);
    PumpLocked(entry, entry->priority_queue_id);
}

bool sessionLastRunFailed(const std::string& session_id) {
    auto entry = SessionRegistry::instance().getSession(session_id);
    if (!entry) return false;
    return entry->last_run_failed.load(std::memory_order_acquire);
}

// 释放该会话的防死循环计数：会话销毁时调。
// 🔴 只加不删 ⇒ 每建过一个会话就永久多一个条目（进程级 map）。
void erasePumpState(const std::string& session_id) {
    std::lock_guard<std::mutex> lk(g_pump_mu);
    g_pump_state.erase(session_id);
}

// 泵状态表条目数（诊断口）：会话销毁后应回落。
size_t pumpStateCount() {
    std::lock_guard<std::mutex> lk(g_pump_mu);
    return g_pump_state.size();
}

}  // namespace midware
