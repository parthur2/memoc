// product/message_queue/message_queue_store.h —— 会话级用户消息队列业务流程封装
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "storage/model/entity/message_queue.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/project/message_queue/message_queue_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class MessageQueueStore {
public:
    friend class ::agent::storage::Storage;
    explicit MessageQueueStore(model::MessageQueueModel& m) : model_(m) {}

    long long add(long long pid, long long conv_id, long long mid, int msgtype,
                  std::string_view message, std::string* err);
    std::vector<model::entity::QueueRow> list(long long pid, long long conv_id,
                                               std::string* err);
    bool updateMessage(long long pid, long long conv_id, long long id,
                       std::string_view message, std::string* err);
    bool setFlag(long long pid, long long conv_id, long long id, int msgflag, std::string* err);
    bool remove(long long pid, long long conv_id, long long id, std::string* err);
    bool removeByIds(long long pid, long long conv_id, const std::vector<long long>& ids,
                     std::string* err);

private:
    model::MessageQueueModel& model_;
    model::MessageQueueModel& messageQueueModel_(long long pid) {
        (void)pid;
        return model::ModelManager::instance().message_queues();
    }
};

}  // namespace agent::storage::product
