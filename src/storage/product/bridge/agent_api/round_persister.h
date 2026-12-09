// product/bridge/agent_api/round_persister.h —— 业务侧封装 RoundEnvelope/RoundLLMFinished/ToolResult 落库
// 用法:RoundPersister().persistRound(ctx, snap, err) 一次写完一整轮。
// 单测只测 persistRound,无需构造完整 AgentContext 流。
#pragma once

#include <string>

#include "infra/entity/context.h"
#include "infra/entity/round.h"

namespace agent::storage::product::bridge {

// RoundSnapshot = infra::Round 的窄视图;这里别名以便业务调用者只 include 此头。
using RoundSnapshot = agent::infra::Round;

class RoundPersister {
public:
    RoundPersister() = default;

    // 落一整轮(对应当前 round 的所有落库事件)
    //   - RoundEnvelope   (新建 roundlist 行)
    //   - ReasoningDelta  (think 流)
    //   - ContentDelta    (content 流)
    //   - ToolCallReported / ToolResultReported (per tool)
    //   - RoundLLMFinished (回写 usage/systemmsg/usermsg)
    //   - RoundFinished   (写 assistant message)
    // 失败:*err 非空;事件用 StorageEventSink 路由。
    // 兼容版:subid 恒 0(主会话),messageId 取 ctx.message_id。
    bool persistRound(const agent::infra::AgentContext& ctx,
                      const RoundSnapshot& snap,
                      std::string* err);

    // Worker-6 扩展:子 agent round 入口
    //   subid      子 agent 序号(主会话 = 0;子 agent = 1..N)
    //   messageId  若非 0,覆盖 ctx.message_id(round 落库时绑定的 assistant message id)
    // 用途:Round.runRound 主循环落库时,把 subid/messageId 从 ctx 里显式传出,
    //      消除此前 hardcode 0 的过渡实现。
    bool persistRound(const agent::infra::AgentContext& ctx,
                      const RoundSnapshot& snap,
                      int subid,
                      long long messageId,
                      std::string* err);
};

}  // namespace agent::storage::product::bridge