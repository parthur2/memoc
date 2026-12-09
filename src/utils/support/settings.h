// support/settings.h —— 统一可配置参数
// 读取优先级：命令行 --key > 环境变量 AGENT_* > registry.db > 结构默认值。
#pragma once

#include "support/json_mini.h"

#include <map>
#include <string>

namespace agent {

// 运行时配置目录名（唯一真源）：<exeDir>\.memoc，其下 agent\<名>.yaml 存 Agent 定义。
// 各处拼路径一律用本常量，不要写死字面量。
constexpr const char kRuntimeConfigDirName[] = ".memoc";

// 一个模型的定义（真源 = registry.db 的 providers ∪ models，映射见 storage/model_catalog.h）
struct ModelDef {
    std::string baseurl, modelid, apikey;
    std::string display_name;         // 别名（models.display_name）：界面展示用；modelid 才是发给 API 的模型名
    std::string api_type = "openai";  // "openai"=Chat Completions(/chat/completions)；"responses"=Responses API(/responses)
    // 端点路径（供应商默认端点 api_endpoints.is_default=1，已做版本段去重）；空 = 回退 /chat/completions。
    std::string endpoint_path;
    std::string model_type = "text";  // text|reasoning|multimodal|code|embedding（视觉=multimodal 派生，唯一事实源）
    int parallel_tool_calls = -1;     // openai 协议：-1=不传(默认并行)；0=false(每轮最多1个tool_call)；1=true(显式并行)
    int max_tool_calls = -1;          // responses 协议：>0 才传(限制一次生成几个tool_call)；-1=不传
    int support_vision = 0;           // 派生字段 = (model_type=="multimodal")
    // 模型上下文限制（真源 = registry.db 的 models.context_window / max_output；0 = 未填 = 未知）。
    // 随 LLMConfig 灌进 ctx ⇒ agent 侧能把它写进 roundlist.usage（模型限制 vs 本轮实际占用）。
    long long context_window = 0;     // 总上下文上限(token)
    long long max_output     = 0;     // 单次输出上限(token)
    // 采样温度（真源 = registry.db 的 models.extra JSON 的 "temperature" 键；0 = 未填 = 用默认 0.7）。
    double   temperature     = 0.0;
    // jinja 模板变量（真源 = registry.db 的 models.extra JSON 的 "chat_template_kwargs" 键；空 = 未填 = 不下发）。
    // 用途 = 控制 reasoning 模型的思考强度（{"enable_thinking":false} 跳过思考 /
    //        {"reasoning_effort":"low"} 降强度）—— llama.cpp 的 Qwen3 模板默认 xhigh 思考，
    //        一次请求能烧几千 token 把上下文顶爆。
    std::string chat_template_kwargs;
};

// 统一可配置参数
struct AgentSettings {
    // 模型
    std::string default_model_id;                      // 默认模型 ID
    std::map<std::string, ModelDef> models;            // id -> model
    // LLM 请求
    int timeout_sec = 60;                              // 请求超时（秒）
    int parallel_tool_calls = -1;                      // openai 协议全局默认：-1=不传；0=false(每轮最多1个tool_call)；1=true
    int max_tool_calls = -1;                           // responses 协议全局默认：>0 才传(限制一次生成几个tool_call)；-1=不传
    // 多轮循环
    int max_rounds = 500;                              // 最大轮数（防失控）
    int max_steps_per_round = 8;                       // 每轮最多执行步骤
    int llm_max_retries = 3;                           // LLM 调用失败后的重试次数（0=不重试；口径=重试次数，不含首次）
    // 同一消息（msg_id）跨轮累计的 LLM 重试上限；超过即中断当前 agent 会话（0=不限）。
    int llm_msg_max_retries = 20;
    bool stop_on_fail = false;                         // 工具失败是否立即终止（false=错误回传 LLM 自愈）
    // 「任务完成」判定（agent.round.*）：1=需要显式完成信号（正文里的 <resultsummary>）；
    // 0=不判信号（零工具调用即算完成 = 旧行为）。
    int completion_signal = 1;
    // 连续几轮「零工具调用且无完成信号」⇒ 起**收尾轮**（0 = 关闭收尾轮 ⇒ 直接判失败）。
    int completion_max_silent = 2;
    // 单轮 LLM 调用**总时长**上限（毫秒）。<=0 = 不限。
    // 🔴 与「单次 recv 超时」是两回事：后者只在**没收到任何数据**时触发，
    //    模型持续吐数据时永远不超时（2026-10-26 现场：单轮空转 29 分钟）。
    int round_timeout_ms = 1200000;
    // 「思考超长」上限（毫秒）：单轮内只吐思考、无正文无工具调用持续这么久 ⇒ 判死循环。
    // 🔴 与 round_timeout_ms 分工：后者是整轮墙钟（20 分钟），这个是思考段预算（15 分钟）。
    int think_timeout_ms = 900000;
    // MCP
    std::string mcp_server;                            // 注入的 MCP server 命令
    // 多 Agent（agent_config.default_main_agent → <exeDir>\.memoc\agent\<name>.yaml）
    // 内置默认 "scheduler"：对应随包部署的 <exeDir>\.memoc\agent\scheduler.yaml（调度者角色）；
    // registry 的 agent.agent.default_main_agent 存在时覆盖它（空串 = 不加载任何 agent yaml）。
    std::string default_main_agent = "scheduler";      // 主角色 Agent 名（agent/*.yaml 文件名，不含扩展名）
    // 子角色 Agent 名（agent_config.worker_agent）：子 Agent 跑哪个 yaml（默认 worker.yaml）。
    std::string worker_agent = "worker";               // 子角色 Agent 名
    // 子 Agent 嵌套深度上限（agent_config.subagent.depth）：1 = 子 Agent 不能再往下派。
    int subagent_depth = 1;
    // 同时在飞的子 Agent 上限（agent_config.subagent.max_concurrent）。
    int subagent_max_concurrent = 4;
    // 子 Agent **重开链深度上限**（agent_config.subagent.resume_max_depth）：1 = 原始 spawn 出来的
    // 并行子 Agent 最多被 agent_resume 重开 1 次（重开出来的那个不能再被重开）。
    int subagent_resume_max_depth = 1;
    // 工具（tools）
    int file_read_per_page = 500;                      // tools.file.read.per_page：file_read 每页行数
    int file_read_max_chars = 256;                     // tools.file.read.max_chars：file_read 每页字符上限（单位 KB）
    int max_write_chars = 50;                          // tools.file.write.max_write_chars：file_write 单次写入内容上限（单位 KB），超限截断
    int proc_output_max_kb = 64;                      // tools.proc.output_max_kb：进程输出保留上限（单位 KB），超限只保留最新
    // 工具说明强制（agent.tool.desc.*）：模型靠 description 判断「这个命令是干什么的」。
    bool        tool_desc_required = true;            // agent.tool.desc.required：是否强制工具必须有说明
    int         tool_desc_min_len = 4;                // agent.tool.desc.min_len：说明的最少字符数
    std::string tool_desc_violation = "skip";         // agent.tool.desc.violation：skip | error | warn
    // guard 循环检测（guard.*）
    bool guard_enabled = true;                         // guard.enabled
    std::size_t guard_min_section_chars = 30;          // guard.min_section_chars：循环段最小字符数
    int guard_max_number_of_cycles = 6;                // guard.max_number_of_cycles：文本段循环判定次数
    std::size_t guard_min_text_chars = 10 * 1024;      // guard.min_text_chars：文本 < 此值不参与循环判断
    int guard_tool_cycle_max = 5;                      // guard.tool_cycle_max：连续相同工具循环阈值
    int guard_tool_group_cycle_max = 5;                // guard.tool_group_cycle_max：3工具组循环阈值
    int guard_tool_max_consecutive_errors = 5;         // guard.tool_max_consecutive_errors：工具连续错误阈值
    int guard_warn_threshold = 5;                      // guard.warn_threshold：循环警告次数，达此值强制 LLM 停止总结
    int loop_exit_threshold = 5;                       // guard.loop_exit_threshold：真实文本循环连续超过此值 → 总结退出
    std::string guard_log_path = "llm.loop.log";     // guard.log_path：循环日志文件
    // guard 重复率检测（agent.guard.*）：本轮文本的**行重复率**超过此值 ⇒ 判「模型空转」。
    // 0 = 关闭该检测。
    // 🔴 现场依据：2026-10-26 round 263 思考 245939 字符 / 3011 行 / 唯一行仅 46（重复率 98.5%）。
    int guard_repeat_ratio = 60;                      // 百分比（0~100）
    // 命中「重复率超限」后的**自动重试**次数：同一轮内重发同一请求。
    // 重试用尽仍重复 ⇒ 才判本轮失败（不重试直接判失败太激进）。
    int guard_repeat_retries = 3;

    // llmlog 日志开关（llmlog.*）：false 关闭对应日志写入（默认全开）
    bool llmlog_trace    = true;   // llmlog.trace     → llm_trace.jsonl（完整交换）
    bool llmlog_tool     = true;   // llmlog.tool      → llm_tool.jsonl（工具调用）
    bool llmlog_request  = true;   // llmlog.request   → llm_request.jsonl（请求）
    bool llmlog_response = true;   // llmlog.response  → llm_response.jsonl（响应事件）
    bool llmlog_content  = true;   // llmlog.content   → llm_content.log（拼接正文）
    bool llmlog_msg      = true;   // llmlog.msg       → llm_msg.log（request body 正文）
    bool llmlog_loop     = true;   // llmlog.loop      → llm.loop.log（guard 循环日志）
    bool llmlog_warn     = true;   // llmlog.warn      → warn.log（警告日志）

    // result 段（result.*）：agent_cli 对话结束后的统计输出
    std::string result_file;                                  // result.file：结果 JSON 落盘路径（空 = 不写文件）
    std::vector<std::string> result_whitelist;               // result.whitelist：强制保留的 glob 列表（命中即不被 gitignore 启发过滤）

    // 模型（default_model_id + models）与其余运行参数的真源都是 registry.db：
    // 模型由 storage/model_catalog.h 灌入，运行参数由 storage/config_apply.h 灌入。
};

} // namespace agent
