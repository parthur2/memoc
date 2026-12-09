// product/op_log/op_log_store.cpp —— 操作日志业务流程实现
#include "op_log/op_log_store.h"

namespace agent::storage::product {

long long OpLogStore::append(long long pid, long long conv_id, long long message_id, int round,
                              std::string_view logtype, std::string_view content,
                              std::string* err) {
    return model_.append(pid, conv_id, message_id, round, logtype, content, err);
}

long long OpLogStore::trim(long long pid, int keep, std::string* err) {
    return model_.trim(pid, keep, err);
}

std::vector<model::entity::OpLogRow> OpLogStore::listBy(long long pid, long long cid,
                                                           int limit, std::string* err) {
    return model_.listBy(pid, cid, limit, err);
}

std::vector<model::entity::OpLogRow> OpLogStore::listByRound(long long pid,
                                                                long long roundid,
                                                                std::string* err) {
    return model_.listByRound(pid, roundid, err);
}

bool OpLogStore::deleteByConv(long long pid, long long cid, std::string* err) {
    return model_.deleteByConv(pid, cid, err);
}

std::vector<model::entity::OpLogRow> OpLogStore::listByLevel(long long pid,
                                                                long long cid,
                                                                std::string_view level,
                                                                std::string* err) {
    return model_.listByLevel(pid, cid, level, err);
}

}  // namespace agent::storage::product