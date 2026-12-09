// infra/entity/defaults.h —— 全局缺省常量(轮数/步数/工具超时)
// 真源唯一:AgentContext 未显式配置时,Core 循环上限 / Round 事件 / prompt 渲染都取这里。
#pragma once

#include <cstddef>

namespace agent::infra {

inline constexpr int kDefaultMaxRounds = 500; // 总轮数上限
inline constexpr int kDefaultMaxSteps  = 8;   // 每轮最多调用工具数

// LLM 调用失败后的重试次数（同一轮内重发同一个请求，不换轮号、不重跑压缩）。
// 0 = 不重试。真源可由 registry 的 agent.round.llm_max_retries 覆盖。
// 🔴 口径 = **重试次数**（不含首次请求）：3 = 最多发 4 次请求。
inline constexpr int kDefaultLlmRetries = 3;

// 同一消息（msg_id）跨轮累计的 LLM 重试上限：超过即**中断当前 agent 会话**并返回中断错误。
// 0 = 不限。真源可由 registry 的 agent.msg.llm_max_retries 覆盖。
// 🔴 与 kDefaultLlmRetries 的分工：那个管「单轮内重发几次」，这个管「整条消息一共重发几次」。
inline constexpr int kDefaultMsgLlmRetries = 20;

// 「任务完成」的判定方式：1 = 需要**显式完成信号**（正文里的 <resultsummary>）；
// 0 = 不判信号（零工具调用即算完成，= 旧行为）。
// 真源可由 registry 的 agent.round.completion_signal 覆盖。
inline constexpr int kDefaultCompletionSignal = 1;

// 连续几轮「零工具调用且无完成信号」⇒ 起**收尾轮**（只交总结 + 摘要，不执行工具）；
// 0 = 关闭收尾轮 ⇒ 零工具无信号直接判失败。
// 真源可由 registry 的 agent.round.completion_max_silent 覆盖。
inline constexpr int kDefaultCompletionMaxSilent = 2;

// 单轮 LLM 调用的**总时长**上限（毫秒）。20 分钟。
// 🔴 这不是「单次 recv 超时」：后者只在长时间没收到数据时触发，模型持续吐数据时永不超时
//    （2026-10-26 现场：单轮空转 29 分钟不报错 ⇒ 任务被拖死、成果全丢）。
// 真源可由 registry 的 agent.round.round_timeout_ms 覆盖（<=0 = 不限）。
inline constexpr int kDefaultRoundTimeoutMs = 1200000;  // 20 分钟

// 「思考超长」上限（毫秒）：单轮内**只吐思考、没有正文也没有工具调用**持续多久 ⇒ 判「陷入死循环」。
// 🔴 与 round_timeout_ms 的分工：后者是**整轮**墙钟（20 分钟），这个是**思考段**预算（15 分钟）
//    ⇒ 慢模型有 5 分钟余量把正文/工具调用吐完，但纯思考拖满 15 分钟就提前打断。
// 真源可由 registry 的 agent.round.think_timeout_ms 覆盖（<=0 = 关闭该判断）。
inline constexpr int kDefaultThinkTimeoutMs = 900000;  // 15 分钟

// 「模型空转」（思考/正文行重复率超阈值）后的自动重试次数。
// 🔴 重复率命中**不直接判失败** ⇒ 先重试，重试用尽仍重复才判本轮失败。
// 真源可由 registry 的 agent.guard.repeat_retries 覆盖。
inline constexpr int kDefaultGuardRepeatRetries = 3;

// shell 工具默认超时(毫秒)。<=0 表示无限等(模型显式传 timeout_ms 时)。
inline constexpr long long kShellDefaultTimeoutMs = 60000;  // 60 秒

// 进程输出保留上限(字节)。超限后**丢弃最旧的、只保留最新**的一段。
// 默认 64KB：够放下一次完整构建的日志尾巴(判断编译成败足够)，又不会让
// proc_status/proc_run 一次返回几百 KB 挤爆 prompt 预算。
// 真源可由 registry 的 agent.tool.proc.output_max_kb 覆盖。
inline constexpr size_t kProcOutputMaxBytes = 64 * 1024;  // 64 KB

}  // namespace agent::infra
