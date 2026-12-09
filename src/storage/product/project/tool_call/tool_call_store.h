// product/tool_call/tool_call_store.h —— 工具调用业务流程封装
#pragma once

#include <string>
#include <vector>

#include "storage/model/entity/tool_call.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/project/tool_call/tool_call_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class ToolCallStore {
public:
    friend class ::agent::storage::Storage;
    explicit ToolCallStore(model::ToolCallModel& m) : model_(m) {}

    // 落一行工具调用；返回新行 toolcall_id（<=0 = 失败，err 非空）。
    // 参数：pid = 项目 id；conv_id = 会话；round_no = 会话累计轮号；msg_id = 消息行号；
    //       subid = 子 Agent 序号（0 = 主会话）；spec = 工具调用内容；err = 出错原因（可空）。
    long long append(long long pid, long long conv_id, int round_no, long long msg_id,
                     long long subid, const model::ToolCallSpec& spec, std::string* err);
    // 该会话的全部工具调用（**不限 subid**）；按 toolcall_id 升序。
    std::vector<model::entity::ToolCallRow> listBy(long long pid, long long conv_id,
                                                    std::string* err);
    // 主会话视角：只取 subid=0 的行（子 Agent 的工具调用不进主会话视图）。
    std::vector<model::entity::ToolCallRow> listByMain(long long pid, long long conv_id,
                                                        std::string* err);
    bool get(long long pid, long long toolcall_id, model::entity::ToolCallRow* out,
             std::string* err);
    bool setResult(long long pid, long long toolcall_id,
                   std::string_view output, std::string_view status,
                   std::string_view errormsg, long long durations_ms,
                   std::string* err);
    bool deleteByConv(long long pid, long long cid, std::string* err);
    // 按 (会话, 子 Agent, 轮号) 取工具调用行；按 toolcall_id 升序。
    std::vector<model::entity::ToolCallRow> listByRound(long long pid, long long conv_id,
                                                          long long subid, long long roundid,
                                                          std::string* err);

private:
    model::ToolCallModel& model_;
    model::ToolCallModel& toolCallModel_(long long pid) {
        (void)pid;
        return model::ModelManager::instance().toolcalls();
    }
};

}  // namespace agent::storage::product