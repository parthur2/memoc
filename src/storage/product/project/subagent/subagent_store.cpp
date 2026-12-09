// product/subagent/subagent_store.cpp —— 子 Agent 业务流程实现
#include "subagent/subagent_store.h"

namespace agent::storage::product {

long long SubAgentStore::create(long long pid, long long conv_id, long long agent_id,
                                long long modelid, const std::string& title,
                                const std::string& message, std::string* err) {
    return model_.create(pid, conv_id, agent_id, modelid, title, message, err);
}

long long SubAgentStore::create(long long pid, long long conv_id, long long msg_id,
                                long long agent_id, long long modelid, int launch_kind,
                                long long resumed_from, const std::string& title,
                                const std::string& message, std::string* err) {
    return model_.create(pid, conv_id, msg_id, agent_id, modelid, launch_kind, resumed_from,
                          title, message, err);
}

std::vector<model::entity::SubAgentRow> SubAgentStore::listByMsg(long long pid, long long conv_id,
                                                                   long long msg_id,
                                                                   std::string* err) {
    return model_.listByMsg(pid, conv_id, msg_id, err);
}

long long SubAgentStore::create(long long pid, long long conv_id, const std::string& title,
                                 const std::string& message, std::string* err) {
    return model_.create(pid, conv_id, 0, 0, title, message, err);
}

bool SubAgentStore::setResult(long long pid, long long sub_id, const std::string& summary,
                                const std::string& result, const std::string& result_summary,
                                std::string* err) {
    return model_.setResult(pid, sub_id, summary, result, result_summary, err);
}

bool SubAgentStore::setState(long long pid, long long sub_id, int runstatus,
                              const std::string& errormsg, std::string* err) {
    return model_.setState(pid, sub_id, runstatus, errormsg, err);
}

bool SubAgentStore::setFileChanges(long long pid, long long sub_id, const std::string& xml,
                                    std::string* err) {
    return model_.setFileChanges(pid, sub_id, xml, err);
}

bool SubAgentStore::setUsage(long long pid, long long sub_id, long long usage_tokens, double performtk,
                             const std::string& tasksteps, std::string* err) {
    return model_.setUsage(pid, sub_id, usage_tokens, performtk, tasksteps, err);
}

bool SubAgentStore::setErrorData(long long pid, long long sub_id, const std::string& errordata,
                                 std::string* err) {
    return model_.setErrorData(pid, sub_id, errordata, err);
}

std::vector<model::entity::SubAgentRow> SubAgentStore::listBy(long long pid, long long conv_id, std::string* err) {
    return model_.listBy(pid, conv_id, err);
}

bool SubAgentStore::get(long long pid, long long subid, model::entity::SubAgentRow* out,
                        std::string* err) {
    return model_.get(pid, subid, out, err);
}

bool SubAgentStore::deleteByConv(long long pid, long long cid, std::string* err) {
    return model_.deleteByConv(pid, cid, err);
}

bool SubAgentStore::setTitle(long long pid, long long subid, std::string_view title,
                             std::string* err) {
    return model_.setTitle(pid, subid, title, err);
}

bool SubAgentStore::setMType(long long pid, long long subid, int mtype,
                             std::string* err) {
    return model_.setMType(pid, subid, mtype, err);
}

bool SubAgentStore::setResumedFrom(long long pid, long long subid, long long resumed_from,
                                   std::string* err) {
    return model_.setResumedFrom(pid, subid, resumed_from, err);
}

std::vector<model::entity::SubAgentRow> SubAgentStore::listResumedFrom(long long pid, long long conv_id,
                                                                       long long subid,
                                                                       std::string* err) {
    return model_.listResumedFrom(pid, conv_id, subid, err);
}

}  // namespace agent::storage::product