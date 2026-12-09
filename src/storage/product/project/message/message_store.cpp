// product/message/message_store.cpp —— 消息业务流程实现（透传 model）
#include "message/message_store.h"

namespace agent::storage::product {

long long MessageStore::append(long long pid, long long sid, std::string_view cid,
                                int round_id, std::string_view role,
                                std::string_view content, std::string_view result_summary,
                                std::string_view model_id, std::string* err) {
    return model_.append(pid, sid, cid, round_id, role, content, result_summary, model_id, err);
}

bool MessageStore::setResult(long long pid, std::string_view cid, long long msg_id,
                               std::string_view result, std::string_view result_summary,
                               std::string* err) {
    return model_.setResult(pid, cid, msg_id, result, result_summary, err);
}

bool MessageStore::setFileChanges(long long pid, std::string_view cid, long long msg_id,
                                   std::string_view xml, std::string* err) {
    return model_.setFileChanges(pid, cid, msg_id, xml, err);
}

bool MessageStore::setTaskSteps(long long pid, std::string_view cid, long long msg_id,
                                 std::string_view xml, std::string* err) {
    return model_.setTaskSteps(pid, cid, msg_id, xml, err);
}

bool MessageStore::setErrorData(long long pid, std::string_view cid, long long msg_id,
                                 std::string_view errordata, std::string* err) {
    return model_.setErrorData(pid, cid, msg_id, errordata, err);
}

bool MessageStore::setUsage(long long pid, std::string_view cid, long long msg_id,
                             long long usage_tokens, double performtk, std::string* err) {
    return model_.setUsage(pid, cid, msg_id, usage_tokens, performtk, err);
}

bool MessageStore::computeUsage(long long pid, long long conv_id, long long msg_id,
                                model::entity::MessageUsage* out, std::string* err) {
    return model_.computeUsage(pid, conv_id, msg_id, out, err);
}

bool MessageStore::recalcUsage(long long pid, long long conv_id, long long msg_id,
                               model::entity::MessageUsage* out, std::string* err) {
    return model_.recalcUsage(pid, conv_id, msg_id, out, err);
}

std::vector<model::entity::MessageRow> MessageStore::listBy(long long pid, long long sid,
                                                              int limit, bool ascending,
                                                              std::string* err) {
    return model_.listBy(pid, sid, limit, ascending, err);
}

std::vector<model::entity::MessageRow> MessageStore::listPage(long long pid, long long sid,
                                                                long long before_id, int limit,
                                                                bool ascending, bool* has_more,
                                                                std::string* err) {
    return model_.listPage(pid, sid, before_id, limit, ascending, has_more, err);
}

std::vector<model::entity::MessageRow> MessageStore::listPageWide(long long pid, long long sid,
                                                                    long long before_id, int limit,
                                                                    bool ascending, bool* has_more,
                                                                    std::string* err) {
    return model_.listPageWide(pid, sid, before_id, limit, ascending, has_more, err);
}

long long MessageStore::countMessages(long long pid, long long conv_id) {
    return model_.countMessages(pid, conv_id);
}

bool MessageStore::get(long long pid, long long msg_id, model::entity::MessageRow* out,
                      std::string* err) {
    return model_.get(pid, msg_id, out, err);
}

bool MessageStore::markStatus(long long pid, long long msg_id, int runstatus,
                              std::string* err) {
    return model_.markStatus(pid, msg_id, runstatus, err);
}

bool MessageStore::deleteByConv(long long pid, long long cid, std::string* err) {
    return model_.deleteByConv(pid, cid, err);
}

std::vector<model::entity::MessageRow> MessageStore::listSince(long long pid, long long cid,
                                                               long long since_ms,
                                                               std::string* err) {
    return model_.listSince(pid, cid, since_ms, err);
}

std::vector<model::entity::MessageRow> MessageStore::listByRunStatus(long long pid,
                                                                       int runstatus,
                                                                       std::string* err) {
    return model_.listByRunStatus(pid, runstatus, err);
}

std::string MessageStore::latestTaskSteps(long long pid, std::string_view cid,
                                           std::string* err) {
    return model_.latestTaskSteps(pid, cid, err);
}

}  // namespace agent::storage::product