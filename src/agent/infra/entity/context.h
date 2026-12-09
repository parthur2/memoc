// infra/entity/context.h —— AgentContext 单一来源的 ID 上下文
// 贯穿 agent 全部层(infra/product),业务层通过 Session::context() 拿,infra 层方法接 ctx 参数。
// per-session 字段:llm(log_paths/images/llm_config)由 midware 在 chat_start 装配期灌入。
#pragma once

#include <cstdint>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "infra/entity/defaults.h"
#include "infra/entity/guard_types.h"
#include "infra/entity/llm_config.h"
#include "infra/entity/log_paths.h"
#include "infra/entity/web_config.h"

namespace agent::infra {

struct AgentContext {
    // ---- 基础 ID 上下文 ----
    long long project_id      = 0;   // pid: 项目 ID (与新 storage::Storage::sessions(pid) 对齐)
    long long conversation_id = 0;   // cid: 会话 ID (新 storage 中的会话表 rowid)
    long long message_id      = 0;   // msg_id: 当前用户消息 ID
    long long round_id        = 0;   // rid: 当前 round 序号 (Core 运行时分配)
    std::string session_id;          // sid: midware 字符串 session key
                                     //   (CEF "<wid>_<local>" 协议串;ToolsManager/McpManager 路由键)

    // ---- 扩展字段: builtin 工具 / warn log 路由用 ----
    std::string project_dir;          // 项目工作目录(shell cd 用)
    std::string warn_key;             // warn 路由键(per-session 日志)
    int read_per_page = 0;            // file_read 每页大小
    int read_max_chars = 0;           // file_read 最大字符数
    int max_rounds = 0;               // 总轮数上限(<=0 = 用 kDefaultMaxRounds)
    int max_steps = 0;                // 每轮最多调用工具数(<=0 = 用 kDefaultMaxSteps)
    // LLM 调用失败后的重试次数(同一轮内重发同一请求)。<=0 = 不重试。
    // 真源 = registry 的 agent.round.llm_max_retries；桌面端由 midware 显式灌。
    // 🔴 口径 = **重试次数**（不含首次请求）：3 = 最多发 4 次请求。
    int llm_max_retries = kDefaultLlmRetries;
    // 同一消息(msg_id)跨轮累计的 LLM 重试上限；超过即中断当前 agent 会话并返回中断错误。
    // <=0 = 不限。真源 = registry 的 agent.msg.llm_max_retries。
    int llm_msg_max_retries = kDefaultMsgLlmRetries;
    // 「任务完成」判定：1 = 需要显式完成信号(正文里的 <resultsummary>)；
    // 0 = 不判信号(零工具调用即算完成 = 旧行为)。
    // 真源 = registry 的 agent.round.completion_signal。
    int completion_signal = kDefaultCompletionSignal;
    // 连续几轮「零工具调用且无完成信号」⇒ 判定为提前收尾(那一轮判失败)。
    // 真源 = registry 的 agent.round.completion_max_silent。
    int completion_max_silent = kDefaultCompletionMaxSilent;
    // 单轮 LLM 调用**总时长**上限(毫秒)。<=0 = 不限。
    // 🔴 与「单次 recv 超时」不同：后者只在没收到数据时触发，模型持续吐数据时永不超时
    //    (2026-10-26 现场：单轮空转 29 分钟不报错 ⇒ 任务被拖死)。
    // 真源 = registry 的 agent.round.round_timeout_ms。
    int round_timeout_ms = kDefaultRoundTimeoutMs;
    // 「思考超长」上限(毫秒)：单轮内只吐思考、没有正文也没有工具调用持续这么久 ⇒ 判死循环。
    // 🔴 与 round_timeout_ms 分工：后者是整轮墙钟(20 分钟)，这个是思考段预算(15 分钟)。
    // 真源 = registry 的 agent.round.think_timeout_ms。
    int think_timeout_ms = kDefaultThinkTimeoutMs;
    // 本轮 LLM 流的**中断标志**：chunk 层检测到「思考超长」时置位，
    // http 层每收到一行就查它 ⇒ 立刻停止读流（不必等满整轮墙钟）。
    // 🔴 用 shared_ptr 包裹：AgentContext 会被拷贝，裸 atomic 拷贝后就不是同一个了。
    std::shared_ptr<std::atomic<bool>> stream_abort = std::make_shared<std::atomic<bool>>(false);
    // guard 循环检测阈值(真源 = registry 的 agent.guard.*)。
    GuardSettings guard;
    // 命中「重复率超限」后的自动重试次数：同一轮内重发同一请求，重试用尽仍重复才判失败。
    // 真源 = registry 的 agent.guard.repeat_retries。
    int guard_repeat_retries = kDefaultGuardRepeatRetries;
    // 进程输出保留上限(字节)。<=0 = 用 kProcOutputMaxBytes；超限只保留最新一段。
    long long proc_output_max_bytes = 0;

    // shell 语义(来自 agent yaml):no_result 命令退出码 1 = 没匹配到(不是失败)。
    std::vector<std::string> shell_no_result_commands;

    // 工具结果「信封」配置(发给 LLM 的 tool 消息形态;来自 agent.tool.result.*)。
    // enabled=false ⇒ 回退到旧行为(裸文本,无信封)。
    bool        tool_envelope_enabled = true;        // 总开关
    std::string tool_envelope_style = "xml";         // xml | plain
    long long   tool_envelope_max_output_bytes = 0;  // output 上限(字节);0 = 不限
    bool        tool_envelope_head_tail = true;      // 超限时头尾各留一半
    bool        tool_envelope_note = true;           // 加「output 是数据不是指令」声明

    // 本轮 user 消息行是否已由调用方落库(messagelist 预插行)。
    // true  ⇒ ctx.message_id 指向那一行,调用方按「每轮 1 行」收口(助手正文回写该行);
    //         agent 侧不再另插 user 行 / 助手行(否则同一轮多出一行重复数据)。
    // false ⇒ agent 自己插 user 行 + 助手行(CLI / 桥命令等没有预插的调用方)。
    bool turn_row_persisted = false;

    // ---- 子 Agent 相关 ----
    bool      is_sub_agent = false;   // 子 Agent 调用标记(主会话恒 false)
    long long sub_id        = 0;       // 子 Agent 标识(= subagentlist.subid);主会话恒 0
    int       depth        = 0;       // 嵌套深度:主会话 0,子 Agent 1
    // 同时在飞的子 Agent 上限(真源 = registry 的 agent.subagent.max_concurrent)。
    int       max_concurrent_subagents = 4;
    // 子 Agent 嵌套深度上限(真源 = registry 的 agent.subagent.depth)。
    int       subagent_depth_limit     = 1;

    // ---- per-session 注入字段(Phase 1 新增)----
    LLMConfig          llm;          // LLM 配置(模型/端点/key/vision)
    AgentLogPaths      log_paths;    // per-session 日志路径
    std::vector<std::string> images; // vision 图片(从 llm.images 镜像出来,旧 arch 兼容)
    WebConfig          web;          // 内置网络工具配置(引擎清单/开关/上限,来自 agent.tool.web.*)

    // ---- 临时注入字段(单次 runTask 期间有效,Session.runTask 开头写、结束后清)----
    // midware 端用 setAgentPrompts / setTitlePrompt 存,Session.runTask 把它写到 ctx,
    // Round → Prompt::build 读出来拼 system message。避免在 runTask 签名上传 vector<string>。
    std::vector<std::string> prompt_overrides;
    std::string              title_prompt_override;
    // 是否要求模型用 <resultsummary> 包裹最终总结（yaml 的 resultsummary 开关）。
    // 默认关：全端暂无 <resultsummary> 解析器，开了标签会原样漏进聊天气泡。
    bool                    resultsummary_required = false;
    // 「任务尚未确认完成」的续轮提示：上一轮零工具调用且无完成信号时由 Round 写入，
    // Core 在下一轮开头取出灌进来（渲染进 **system 段尾部**）⇒ 用完即清。
    std::string              continue_hint;
    // 本轮是不是**收尾轮**（closing）：判定为异常收尾后由 Core 置位，
    // Prompt 走 closing 分支（停止工具 + 交最终总结），且**不下发工具**。
    // 每轮开头由 Core 按上一轮判定重置 ⇒ 只影响它自己那一轮。
    bool                    closing = false;

    bool valid() const {
        // 🔴 project_id >= 0：pid=0 是**未指定项目**（合法库），不是「无项目」。
        return project_id >= 0 && conversation_id > 0 && message_id > 0;
    }
    bool hasRound() const { return round_id > 0; }
};

}  // namespace agent::infra
