// product/op_log/op_log_store.h —— 操作日志业务流程封装
#pragma once

#include <string>

#include "storage/model/manager/model_manager.h"
#include "storage/model/project/op_log/op_log_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class OpLogStore {
public:
    friend class ::agent::storage::Storage;
    explicit OpLogStore(model::OpLogModel& m) : model_(m) {}

    long long append(long long pid, long long conv_id, long long message_id, int round,
                     std::string_view logtype, std::string_view content,
                     std::string* err);
    long long trim(long long pid, int keep, std::string* err);
    std::vector<model::entity::OpLogRow> listBy(long long pid, long long cid, int limit,
                                                  std::string* err);
    std::vector<model::entity::OpLogRow> listByRound(long long pid, long long roundid,
                                                       std::string* err);
    bool deleteByConv(long long pid, long long cid, std::string* err);
    std::vector<model::entity::OpLogRow> listByLevel(long long pid, long long cid,
                                                       std::string_view level,
                                                       std::string* err);

private:
    model::OpLogModel& model_;
    model::OpLogModel& opLogModel_(long long pid) {
        (void)pid;
        return model::ModelManager::instance().oplogs();
    }
};

}  // namespace agent::storage::product