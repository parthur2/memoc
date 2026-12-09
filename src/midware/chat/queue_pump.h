// queue_pump.h —— 会话消息队列的后端消费者：run 收口后自动续跑下一轮。
#pragma once

#include "../_util/midware.h"

#include <memory>
#include <string>

namespace midware {

// 这次触发队列泵的结果（queue_pump 命令回包用）。
struct PumpOutcome {
    bool started = false;   // 本次真的起了新一轮
    bool running = false;   // 这个会话当前有一轮在跑（可能是后端刚自动起的）
};

// 前端兜底触发（切会话 / 冷启动 / 入队后）：请后端看一眼队列。
// priority_id > 0 ⇒ 该队列行优先当队首（用户「停止&插入」指定），消费后清空。
PumpOutcome PumpQueueNow(const std::string& session_id, long long priority_id = 0);

// 本轮 run 收口后调用：队列里还有待发普通项 ⇒ 起下一轮（消费队首 + 全部插入项）。
void PumpQueueAfterRound(const std::shared_ptr<SessionEntry>& entry);

// 会话「上次收口是不是失败」（LLM 调用失败等）⇒ 队列消费闸门开着。
// 前端据此把用户新发的消息**直接发送**（不入队）：任务没做完，队列里的消息不许抢占。
bool sessionLastRunFailed(const std::string& session_id);

// 释放该会话的队列泵状态（防死循环计数）。
// 🔴 为什么必须真的删条目：泵状态是**进程级** map（sid → 队首行 id + 连续次数），
//    只加不删 ⇒ 每建过一个会话就永久多一个条目。
void erasePumpState(const std::string& session_id);

// 当前泵状态表里的条目数（诊断口：会话销毁后应回落）。
size_t pumpStateCount();

}  // namespace midware
