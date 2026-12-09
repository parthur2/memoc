// product/subagent/sub_agent_stream.h —— 子 Agent 实时流的对外出口
// 子 Agent 跑在子会话里（sid = 父sid#subN）⇒ 它的 uipc 事件走不到父会话通道。
// 本文件给出独立出口：agent 层把实时事件交给 midware，midware 用**父 sid** 推给前端。
#pragma once

#include <functional>
#include <string>

namespace agent::product::subagent {

// 子 Agent 的一条实时事件。
struct SubAgentEvent {
    std::string parent_sid;    // 父会话 sid（midware 按它路由到父会话的通道）
    std::string tool_call_id;  // 父会话里那次调度工具调用的 id（midware 据它定位工具卡）
    long long   subid = 0;     // 子 Agent 的 subid（= subagentlist.subid）
    int         round = 0;     // 子 Agent 自己的轮号
    std::string kind;          // begin|round_begin|content|reasoning|tool|round_end|done
    std::string text;          // 正文 / 思考
    std::string action;        // 工具名
    std::string target;        // 工具目标
    std::string output;        // 工具输出
    std::string err;           // 工具失败原因
    bool        ok = true;     // 工具成功与否
    long long   ms = 0;        // 工具耗时
    int         step = 0;      // 工具步号（子会话内）
    std::string status;        // done 事件的状态文本（完成 / 失败 / 已中断）
    long long   tokens = 0;    // 该轮 token 消耗（输入+输出；0 = 未知）
    double      tps = 0.0;     // 该轮输出速度（token/秒；0 = 未知）
};

// 子 Agent 实时流的处理函数（midware 注册；未注册时事件被静默丢弃）。
using SubAgentEventFn = std::function<void(const SubAgentEvent&)>;

// 注册处理函数（进程级单槽；传空 = 注销）。
void setSubAgentEventFn(SubAgentEventFn fn);

// 发一条子 Agent 实时事件（未注册处理函数时静默丢弃）。
void emitSubAgentEvent(const SubAgentEvent& ev);

}  // namespace agent::product::subagent
