// midware/chat_turns.h —— 会话历史的一条记录
#pragma once
#include <string>

namespace midware {

struct ChatTurn {
    std::string role;          // "user" / "assistant"
    std::string text;          // 用户输入或 LLM 最终总结
    long long at_ms = 0;       // 该轮完成时的 epoch ms（assistant 才有意义；user 由 chat_start 写入）
};

} // namespace midware
