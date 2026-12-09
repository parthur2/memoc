// product/subagent/subagent_store.h —— 子 Agent 业务流程封装
#pragma once

#include <string>

#include "storage/model/manager/model_manager.h"
#include "storage/model/project/subagent/subagent_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class SubAgentStore {
public:
    friend class ::agent::storage::Storage;
    explicit SubAgentStore(model::SubAgentModel& m) : model_(m) {}

    // 建子 Agent 行；返回**新行的 subid**（<=0 = 失败，err 非空）。
    // 参数：pid = 项目 id；conv_id = 会话；agent_id = agentlist.agent_id；modelid = models.mid；
    //       title/message = 任务书标题与正文；err = 出错原因（可空）。
    long long create(long long pid, long long conv_id, long long agent_id, long long modelid,
                     const std::string& title, const std::string& message, std::string* err);
    // 建子 Agent 行（**带父消息归属 + 派生方式 + 重开血缘**）：msg_id = 派生出它的父消息
    // （= messagelist.msg_id）；launch_kind = 1 串行 / 2 并行 / 0 未知；
    // resumed_from = 0 原始 spawn / >0 从那个 subid 重开出来的。
    // 参数：同 create，另加 msg_id / launch_kind / resumed_from。返回：新行的 subid（<=0 = 失败，err 非空）。
    long long create(long long pid, long long conv_id, long long msg_id, long long agent_id,
                     long long modelid, int launch_kind, long long resumed_from,
                     const std::string& title, const std::string& message, std::string* err);
    // 按消息列子 Agent（该消息派生了哪些子 Agent；msg_id=0 时列全部）。
    std::vector<model::entity::SubAgentRow> listByMsg(long long pid, long long conv_id,
                                                       long long msg_id, std::string* err);
    // 兼容旧调用：agent_id / modelid 落 0（= 不指定执行 Agent 与模型）。
    // 参数：pid = 项目 id；conv_id = 所属会话；title/message = 任务书标题与正文；err = 出错原因（可空）。
    long long create(long long pid, long long conv_id, const std::string& title,
                     const std::string& message, std::string* err);
    bool setResult(long long pid, long long sub_id, const std::string& summary,
                   const std::string& result, const std::string& result_summary,
                   std::string* err);
    // 写运行状态与失败原因。
    // 参数：pid = 项目 id；sub_id = subagentlist.subid；runstatus = 0..4；errormsg = 失败原因；err = 出错原因（可空）。
    bool setState(long long pid, long long sub_id, int runstatus,
                  const std::string& errormsg, std::string* err);
    // 写文件改动清单（<changelist> XML 原文）。
    // 参数：pid = 项目 id；sub_id = subagentlist.subid；xml = 变更清单原文；err = 出错原因（可空）。
    bool setFileChanges(long long pid, long long sub_id, const std::string& xml,
                        std::string* err);
    // 写该子 Agent 的用量口径（各轮 token 合计 / performtk 平均 / 任务步骤清单）。
    // 参数：pid = 项目 id；sub_id = subagentlist.subid；usage_tokens = 各轮 token 合计；
    //       performtk = 各轮 performtk 平均；tasksteps = <section tp=tasksteps> 原文；err = 出错原因（可空）。
    bool setUsage(long long pid, long long sub_id, long long usage_tokens, double performtk,
                  const std::string& tasksteps, std::string* err);
    // 写**错误明细**（errordata 列；JSON 原文 = 原因 + 模块 + 定位 ID）。
    // 参数：pid = 项目 id；sub_id = subagentlist.subid；errordata = JSON 原文；err = 出错原因（可空）。
    bool setErrorData(long long pid, long long sub_id, const std::string& errordata,
                      std::string* err);
    std::vector<model::entity::SubAgentRow> listBy(long long pid, long long conv_id, std::string* err);
    bool get(long long pid, long long subid, model::entity::SubAgentRow* out,
             std::string* err);
    bool deleteByConv(long long pid, long long cid, std::string* err);
    bool setTitle(long long pid, long long subid, std::string_view title, std::string* err);
    bool setMType(long long pid, long long subid, int mtype, std::string* err);
    // 写重开血缘（这一行是从哪个 subid 重开出来的；0 = 原始 spawn）。
    bool setResumedFrom(long long pid, long long subid, long long resumed_from, std::string* err);
    // 反查「谁是从这个 subid 重开出来的」（判「已被重开过」用）。
    std::vector<model::entity::SubAgentRow> listResumedFrom(long long pid, long long conv_id,
                                                              long long subid, std::string* err);

private:
    model::SubAgentModel& model_;
    model::SubAgentModel& subAgentModel_(long long pid) {
        (void)pid;
        return model::ModelManager::instance().subagents();
    }
};

}  // namespace agent::storage::product