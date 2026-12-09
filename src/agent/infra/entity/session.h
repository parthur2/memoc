// infra/entity/session.h —— Session 数据结构(完整多轮对话)
#pragma once

#include <string>
#include <vector>

#include "infra/entity/message.h"
#include "infra/entity/round.h"

namespace agent::infra {

// Session = 整个对话任务的消息历史 + 多个 round 记录
struct Session {
    long long                project_id      = 0;
    long long                conversation_id = 0;
    std::vector<Message>     messages;       // 全量消息历史(跨 round)
    std::vector<Round>       rounds;         // 各 round 记录
    int                      base_round_no   = 0;  // 本次任务起始的 round 序号(= 落库的轮次基数)
};

}  // namespace agent::infra