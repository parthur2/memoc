// midware/_util/midware_storage_queue.cpp —— midware 存储适配层:会话消息队列(project 库)
// 队列存「待发」的用户消息:入队一律追加队尾(不插队),消费时取出即删 ⇒ 已发生/正在发生的自然不在列表里。
#include "midware/_util/midware_storage_impl.h"

namespace midware {

long long Store::addQueueItem(long long pid, long long conv_id, long long mid, int msgtype,
                              const std::string& message, std::string* err) {
    return agent::storage::Storage::instance().messageQueues(pid)
        .add(pid, conv_id, mid, msgtype, message, err);
}

std::vector<QueueRow> Store::listQueueItems(long long pid, long long conv_id, std::string* err) {
    const auto rows = agent::storage::Storage::instance().messageQueues(pid)
        .list(pid, conv_id, err);
    std::vector<QueueRow> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        QueueRow q;
        q.id           = r.msgqueue_id;
        q.project_id   = r.project_id;
        q.conv_id      = r.conv_id;
        q.mid          = r.mid;
        q.msgtype      = r.msgtype;
        q.msgflag      = r.msgflag;
        q.message      = r.message;
        q.created_at   = r.created_at;
        q.last_update  = r.last_update;
        q.sort         = r.sort;
        out.push_back(std::move(q));
    }
    return out;
}

bool Store::updateQueueItem(long long pid, long long conv_id, long long id,
                            const std::string& message, std::string* err) {
    return agent::storage::Storage::instance().messageQueues(pid)
        .updateMessage(pid, conv_id, id, message, err);
}

bool Store::setQueueFlag(long long pid, long long conv_id, long long id, int msgflag,
                         std::string* err) {
    return agent::storage::Storage::instance().messageQueues(pid)
        .setFlag(pid, conv_id, id, msgflag, err);
}

bool Store::removeQueueItem(long long pid, long long conv_id, long long id, std::string* err) {
    return agent::storage::Storage::instance().messageQueues(pid)
        .remove(pid, conv_id, id, err);
}

bool Store::removeQueueItems(long long pid, long long conv_id,
                             const std::vector<long long>& ids, std::string* err) {
    return agent::storage::Storage::instance().messageQueues(pid)
        .removeByIds(pid, conv_id, ids, err);
}

bool Store::setRoundInsertMsg(long long pid, long long conv_id, long long message_id,
                               const std::string& insert_msg, std::string* err) {
    return agent::storage::Storage::instance().rounds(pid)
        .setInsertMsgByMessage(pid, conv_id, message_id, insert_msg, err);
}

}  // namespace midware
