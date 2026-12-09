// product/tool_call/tool_call_store.cpp —— 工具调用业务流程实现
#include "tool_call/tool_call_store.h"

namespace agent::storage::product {

// 落一行工具调用；返回新行 toolcall_id（<=0 = 失败，err 非空）。
// 参数：pid = 项目 id；conv_id = 会话；round_no = 会话累计轮号；msg_id = 消息行号；
//       subid = 子 Agent 序号（0 = 主会话）；spec = 工具调用内容；err = 出错原因（可空）。
long long ToolCallStore::append(long long pid, long long conv_id, int round_no,
                                 long long msg_id, long long subid,
                                 const model::ToolCallSpec& spec, std::string* err) {
    return model_.append(pid, conv_id, round_no, msg_id, subid, spec, err);
}

// 该会话的全部工具调用（**不限 subid**）；按 toolcall_id 升序。
std::vector<model::entity::ToolCallRow> ToolCallStore::listBy(long long pid, long long conv_id,
                                                                std::string* err) {
    return model_.listBy(pid, conv_id, err);
}

// 主会话视角：只取 subid=0 的行（子 Agent 的工具调用不进主会话视图）。
std::vector<model::entity::ToolCallRow> ToolCallStore::listByMain(long long pid,
                                                                    long long conv_id,
                                                                    std::string* err) {
    return model_.listByMain(pid, conv_id, err);
}

bool ToolCallStore::get(long long pid, long long toolcall_id,
                        model::entity::ToolCallRow* out, std::string* err) {
    return model_.get(pid, toolcall_id, out, err);
}

bool ToolCallStore::setResult(long long pid, long long toolcall_id,
                              std::string_view output, std::string_view status,
                              std::string_view errormsg, long long durations_ms,
                              std::string* err) {
    return model_.setResult(pid, toolcall_id, output, status, errormsg, durations_ms, err);
}

bool ToolCallStore::deleteByConv(long long pid, long long cid, std::string* err) {
    return model_.deleteByConv(pid, cid, err);
}

// 按 (会话, 子 Agent, 轮号) 取工具调用行；按 toolcall_id 升序。
std::vector<model::entity::ToolCallRow> ToolCallStore::listByRound(long long pid,
                                                                     long long conv_id,
                                                                     long long subid,
                                                                     long long roundid,
                                                                     std::string* err) {
    return model_.listByRound(pid, conv_id, subid, roundid, err);
}

}  // namespace agent::storage::product