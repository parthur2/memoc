// model/op_log/op_log_model.h —— OpLogModel（针对 oplogs 表）
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/op_log.h"

namespace agent::storage::model {

class OpLogModel {
private:
    friend class ProjectModels;
    explicit OpLogModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    long long append(long long pid, long long conv_id, long long message_id, int round,
                     std::string_view logtype, std::string_view content,
                     std::string* err);
    long long trim(long long pid, int keep, std::string* err);
    std::vector<entity::OpLogRow> listBy(long long pid, long long cid, int limit,
                                          std::string* err);
    std::vector<entity::OpLogRow> listByRound(long long pid, long long roundid,
                                                std::string* err);
    bool deleteByConv(long long pid, long long cid, std::string* err);
    std::vector<entity::OpLogRow> listByLevel(long long pid, long long cid,
                                                std::string_view level,
                                                std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
};

}  // namespace agent::storage::model