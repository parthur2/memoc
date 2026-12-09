// product/round/round_store.cpp —— 轮次业务流程实现（透传 model）
#include "round/round_store.h"

namespace agent::storage::product {

long long RoundStore::ensure(long long pid, long long conv_id, int round_no,
                              int subid, long long messageId,
                              std::string_view model_id, std::string_view systemmsg,
                              std::string_view usermsg, std::string* err) {
    return model_.ensure(pid, conv_id, round_no, subid, messageId, model_id, systemmsg, usermsg, err);
}

long long RoundStore::insertCompressRound(long long pid, long long conv_id, int round_no,
                                          int subid, long long messageId,
                                          const model::entity::CompressRoundSpec& spec,
                                          std::string* err) {
    return model_.insertCompressRound(pid, conv_id, round_no, subid, messageId, spec, err);
}

bool RoundStore::updateLLM(long long pid, long long conv_id, int subid, int round_no,
                            std::string_view systemmsg, std::string_view usermsg,
                            long long usage_tokens, double performtk, std::string* err) {
    return model_.updateLLM(pid, conv_id, subid, round_no, systemmsg, usermsg, usage_tokens, performtk, err);
}

bool RoundStore::appendThink(long long pid, long long conv_id, int subid, int round_no,
                              std::string_view text, std::string* err) {
    return model_.appendThink(pid, conv_id, subid, round_no, text, err);
}

bool RoundStore::appendContent(long long pid, long long conv_id, int subid, int round_no,
                                std::string_view text, std::string* err) {
    return model_.appendContent(pid, conv_id, subid, round_no, text, err);
}

bool RoundStore::setToolCalls(long long pid, long long conv_id, int subid, int round_no,
                              std::string_view toolcalls, std::string* err) {
    return model_.setToolCalls(pid, conv_id, subid, round_no, toolcalls, err);
}

bool RoundStore::setSection(long long pid, long long conv_id, int subid, int round_no,
                            std::string_view section, std::string* err) {
    return model_.setSection(pid, conv_id, subid, round_no, section, err);
}

bool RoundStore::setUsage(long long pid, long long conv_id, int subid, int round_no,
                          std::string_view usage_json, std::string* err) {
    return model_.setUsage(pid, conv_id, subid, round_no, usage_json, err);
}

bool RoundStore::setCompressedCtx(long long pid, long long conv_id, int subid, int round_no,
                                  std::string_view compressed_ctx, std::string* err) {
    return model_.setCompressedCtx(pid, conv_id, subid, round_no, compressed_ctx, err);
}

bool RoundStore::setError(long long pid, long long conv_id, int subid, int round_no,
                          std::string_view error, std::string* err) {
    return model_.setError(pid, conv_id, subid, round_no, error, err);
}

bool RoundStore::setInsertMsgByMessage(long long pid, long long conv_id, long long message_id,
                                       std::string_view insert_msg, std::string* err) {
    return model_.setInsertMsgByMessage(pid, conv_id, message_id, insert_msg, err);
}

std::vector<model::entity::RoundRow> RoundStore::listBy(long long pid, long long conv_id,
                                                          std::string* err) {
    return model_.listBy(pid, conv_id, err);
}

std::vector<model::entity::RoundRow> RoundStore::listBySub(long long pid, long long conv_id,
                                                            long long subid, std::string* err) {
    return model_.listBySub(pid, conv_id, subid, err);
}

std::vector<model::entity::RoundRow> RoundStore::listByMessageIds(
    long long pid, const std::vector<long long>& message_ids, std::string* err) {
    return model_.listByMessageIds(pid, message_ids, err);
}

long long RoundStore::countByConv(long long pid, long long conv_id, std::string* err) {
    return model_.countByConv(pid, conv_id, err);
}

long long RoundStore::countAllByConv(long long pid, long long conv_id, std::string* err) {
    return model_.countAllByConv(pid, conv_id, err);
}

long long RoundStore::countMainByConv(long long pid, long long conv_id, std::string* err) {
    return model_.countMainByConv(pid, conv_id, err);
}

long long RoundStore::countByConvSub(long long pid, long long conv_id, long long subid,
                                      std::string* err) {
    return model_.countByConvSub(pid, conv_id, subid, err);
}

long long RoundStore::countByMessageId(long long pid, long long message_id, std::string* err) {
    return model_.countByMessageId(pid, message_id, err);
}

bool RoundStore::get(long long pid, long long conv_id, int subid, int round_no,
                     model::entity::RoundRow* out, std::string* err) {
    return model_.get(pid, conv_id, subid, round_no, out, err);
}

bool RoundStore::getByRowId(long long pid, long long conv_id, long long subid,
                             long long round_id, model::entity::RoundRow* out, std::string* err) {
    return model_.getByRowId(pid, conv_id, subid, round_id, out, err);
}

bool RoundStore::deleteByConv(long long pid, long long conv_id, std::string* err) {
    return model_.deleteByConv(pid, conv_id, err);
}

bool RoundStore::markEnd(long long pid, long long conv_id, int subid, int round_no,
                         long long lastupdate_ms, std::string* err) {
    return model_.markEnd(pid, conv_id, subid, round_no, lastupdate_ms, err);
}

std::vector<model::entity::RoundRow> RoundStore::listByRound(long long pid, long long conv_id,
                                                                int sub_id,
                                                                long long since_round_no,
                                                                std::string* err) {
    return model_.listByRound(pid, conv_id, sub_id, since_round_no, err);
}

}  // namespace agent::storage::product
