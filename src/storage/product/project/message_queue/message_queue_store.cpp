// product/message_queue/message_queue_store.cpp —— 会话级用户消息队列业务流程实现（透传 model）
#include "message_queue/message_queue_store.h"

namespace agent::storage::product {

long long MessageQueueStore::add(long long pid, long long conv_id, long long mid,
                                 int msgtype, std::string_view message, std::string* err) {
    return model_.add(pid, conv_id, mid, msgtype, message, err);
}

std::vector<model::entity::QueueRow> MessageQueueStore::list(long long pid, long long conv_id,
                                                              std::string* err) {
    return model_.list(pid, conv_id, err);
}

bool MessageQueueStore::updateMessage(long long pid, long long conv_id, long long id,
                                      std::string_view message, std::string* err) {
    return model_.updateMessage(pid, conv_id, id, message, err);
}

bool MessageQueueStore::setFlag(long long pid, long long conv_id, long long id,
                                int msgflag, std::string* err) {
    return model_.setFlag(pid, conv_id, id, msgflag, err);
}

bool MessageQueueStore::remove(long long pid, long long conv_id, long long id,
                               std::string* err) {
    return model_.remove(pid, conv_id, id, err);
}

bool MessageQueueStore::removeByIds(long long pid, long long conv_id,
                                    const std::vector<long long>& ids, std::string* err) {
    return model_.removeByIds(pid, conv_id, ids, err);
}

}  // namespace agent::storage::product
