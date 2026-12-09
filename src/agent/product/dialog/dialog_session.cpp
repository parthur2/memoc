// product/dialog/dialog_session.cpp —— DialogSession 接入新 storage
// Phase 14: 用 HistoryLoader 从新 storage::Storage 拉历史。
#include "product/dialog/dialog_session.h"

#include "storage/product/bridge/agent_api/history_loader.h"
#include "storage/product/bridge/agent_api/session_lifecycle.h"

namespace agent::product {

bool DialogSession::load(long long pid, long long cid, std::string* err) {
    cid_ = cid;
    messages_.clear();
    // 🔴 pid=0 是**未指定项目**（合法库 <root>/<ws>/0/project.db），不是「没 pid」。
    //   旧判据 pid<=0 会把未指定项目会话的历史**清空** ⇒ LLM 请求只剩本轮提问（上下文断链）。
    if (pid < 0) {
        // 没 pid 就不读库(测试 / 单轮场景)
        return true;
    }
    using agent::storage::product::bridge::HistoryLoader;
    HistoryLoader loader;
    auto msgs = loader.load(pid, cid, /*limit*/1000, /*ascending*/true, err);
    messages_ = std::move(msgs);
    return true;
}

bool DialogSession::save(std::string* err) {
    // 落盘由 Round.runRound 内部每轮即时推 StorageEventSink
    // DialogSession.save 只做 session 级 meta(目前 no-op)
    (void)err;
    return true;
}

void DialogSession::reset(long long cid) {
    cid_ = cid;
    messages_.clear();
}

std::vector<agent::infra::Message>& DialogSession::all() { return messages_; }
void DialogSession::set(std::vector<agent::infra::Message> msgs) { messages_ = std::move(msgs); }
void DialogSession::push(agent::infra::Message msg) { messages_.push_back(std::move(msg)); }

}  // namespace agent::product