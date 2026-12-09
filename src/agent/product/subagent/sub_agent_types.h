// product/subagent/sub_agent_types.h —— 子 Agent 模块的公共类型与状态常量
// 子 Agent 状态口径 = project.db.subagentlist.runstatus(唯一真源在存储层)。
#pragma once

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_def.h"

namespace agent::product::subagent {

// ---- 子 Agent 运行状态(= subagentlist.runstatus)----
inline constexpr int kSubAgentCreated     = 0;  // 已创建(还没起跑)
inline constexpr int kSubAgentRunning     = 1;  // 运行中
inline constexpr int kSubAgentDone        = 2;  // 已完成
inline constexpr int kSubAgentFailed      = 3;  // 失败
inline constexpr int kSubAgentInterrupted = 4;  // 已中断(可恢复)

// ---- 子 Agent 派生方式(= subagentlist.launch_kind)----
inline constexpr int kLaunchUnknown  = 0;  // 未知(老数据；读侧按 toolcalls 出参反推兜底)
inline constexpr int kLaunchSerial   = 1;  // 串行：agent_invoke(阻塞到完成)
inline constexpr int kLaunchParallel = 2;  // 并行：agent_spawn(立即返回 subid)

// 状态词(给模型看的)；未知状态 ⇒ "unknown"。
inline const char* runStatusText(int runstatus) {
    switch (runstatus) {
        case kSubAgentCreated:     return "created";
        case kSubAgentRunning:     return "running";
        case kSubAgentDone:        return "done";
        case kSubAgentFailed:      return "failed";
        case kSubAgentInterrupted: return "interrupted";
        default:                   return "unknown";
    }
}

// 派生方式词(给模型看的)；未知 ⇒ "unknown"。
inline const char* launchKindText(int launch_kind) {
    switch (launch_kind) {
        case kLaunchSerial:   return "serial";
        case kLaunchParallel: return "parallel";
        default:              return "unknown";
    }
}

// 11 个调度/查询工具的工具名(子 Agent 的工具集要剥掉它们,防递归)。
// 🔴 2026-10-31 补 agent_cancel：上一轮加了它的 ToolDef 与执行却漏了这份清单
//    ⇒ isSchedulerTool("agent_cancel") 为假 ⇒ 子 Agent 能取消兄弟 Agent。清单须与 toolDefs() 一致。
inline const std::vector<std::string>& schedulerToolNames() {
    static const std::vector<std::string> kNames = {
        "agent_invoke", "agent_spawn", "agent_wait", "agent_resume", "agent_cancel",
        "agent_list", "agent_result", "agent_history",
        "conv_list", "conv_messages", "conv_roundlist"};
    return kNames;
}

// 派生类工具名（会**派生子 Agent** 的）—— spawns_subagent 标志的**唯一真源**。
// 🔴 工具的 ToolDef 里逐个手写这个标志（判定下沉到工具自己）；这份清单给闸门做交叉校验：
//    清单里有却没声明、或声明了却没进清单 ⇒ 闸门当场报红（新增派生工具不会让闸门假红）。
inline const std::vector<std::string>& subAgentSpawnToolNames() {
    static const std::vector<std::string> kNames = {"agent_invoke", "agent_spawn", "agent_resume"};
    return kNames;
}

// 是不是派生类工具（会派生子 Agent）。
inline bool isSubAgentSpawnTool(const std::string& name) {
    const auto& names = subAgentSpawnToolNames();
    return std::find(names.begin(), names.end(), name) != names.end();
}

// 子 Agent 的轮次上限 = **与主 Agent 同一个 max_rounds**。
// 🔴 口径（2026-10-30 用户明确）：给 LLM 足够的空余轮次把长任务做完 ——
//    子 Agent 空转是**代码逻辑问题**，不靠「压轮次」掩盖；父会话没给上限(<=0) ⇒ 与主 Agent 同走内核默认值。
inline int childMaxRounds(int parent_max_rounds) {
    return parent_max_rounds > 0 ? parent_max_rounds : agent::infra::kDefaultMaxRounds;
}

// 是否是调度/查询工具(子 Agent 默认拿不到)。
inline bool isSchedulerTool(const std::string& name) {
    const auto& names = schedulerToolNames();
    return std::find(names.begin(), names.end(), name) != names.end();
}

// 从正文里抠出 <resultsummary>…</resultsummary>；没有 ⇒ 空串。
inline std::string extractResultSummary(const std::string& content) {
    const std::string open = "<resultsummary>";
    const std::string close = "</resultsummary>";
    const size_t b = content.find(open);
    if (b == std::string::npos) return std::string();
    const size_t e = content.find(close, b);
    if (e == std::string::npos) return std::string();
    return content.substr(b + open.size(), e - b - open.size());
}

// 按字符数截断(中文按字符算,不是字节)。
inline std::string clipByChars(const std::string& s, size_t max_chars) {
    size_t count = 0;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = (unsigned char)s[i];
        size_t len = 1;
        if ((c >> 5) == 0x6) len = 2;
        else if ((c >> 4) == 0xE) len = 3;
        else if ((c >> 3) == 0x1E) len = 4;
        if (count + 1 > max_chars) break;
        ++count;
        i += len;
    }
    return s.substr(0, i);
}

// 子 Agent 的运行参数(由父会话 midware 在装配期灌一次)。
// 🔴 agent 层不允许 include midware 头(midware 在 agent 之上)⇒ 走这个注入通道。
struct SubAgentConfig {    // 子 Agent 跑哪个 yaml(worker.yaml 的文件名)。
    std::string worker_agent_name = "worker";
    // worker.yaml 的 prompt 段(多行文本,逐段进 system prompt)。
    std::vector<std::string> worker_prompt_segments;
    // worker.yaml 的 allowed_tools 白名单(工具名);空 = 用「builtin 基线 − 调度工具」。
    std::vector<std::string> worker_allowed_tools;
    // worker 是否要求用 <resultsummary> 包裹最终总结(worker.yaml 的 resultsummary 开关)。
    bool worker_result_summary_required = true;
    // worker 的 shell 语义:退出码 1 = 「没匹配到」而不是失败(worker.yaml 的 shell_no_result_commands)。
    std::vector<std::string> worker_shell_no_result_commands;
    // worker 在 registry.db agentlist 里的 agent_id(落 subagentlist.agent_id)。
    long long worker_agent_id = 0;
    // 同时在飞的子 Agent 上限(与 ctx.max_concurrent_subagents 同口径)。
    int max_concurrent = 4;
    // 子 Agent 嵌套深度上限(与 ctx.subagent_depth_limit 同口径)。
    int depth_limit = 1;
    // 🔴 **重开链深度上限**：一个子 Agent 最多能被重开几代。
    //    0 = 原始 spawn 出来的（深度 0）；1 = 从它重开出来的（深度 1）。
    //    「深度 < 本值」的子 Agent 才允许 resume ⇒ 默认 1 ⇒ 每个原始并行子 Agent 最多重开 1 次。
    int resume_max_depth = 1;
};

// 配置存储(进程级单例,加锁访问)。
inline std::mutex& subAgentConfigMutex() {
    static std::mutex m;
    return m;
}

inline SubAgentConfig& subAgentConfigRef() {
    static SubAgentConfig cfg;
    return cfg;
}

// 灌子 Agent 运行参数(父会话 midware 装配期调一次；线程安全)。
// 参数:cfg = 子 Agent 运行参数(worker 角色档案 + 两项上限)。
inline void setSubAgentConfig(const SubAgentConfig& cfg) {
    std::lock_guard<std::mutex> g(subAgentConfigMutex());
    subAgentConfigRef() = cfg;
}

// 取当前生效的子 Agent 运行参数(线程安全,返回副本)。
inline SubAgentConfig subAgentConfig() {
    std::lock_guard<std::mutex> g(subAgentConfigMutex());
    return subAgentConfigRef();
}

// 起一个子 Agent 的入参(任务书 + 执行 Agent)。
struct SubAgentSpec {
    std::string title;                // 任务标题
    std::string message;              // 任务书(子 Agent 能看到的唯一任务描述)
    long long   agent_id = 0;         // registry.db agentlist.agent_id(必须 is_subagent=1)
    long long   model_mid = 0;        // models.mid(0 = 用父会话模型)
    int         timeout_sec = 0;      // 超时秒数(0 = 不限)
    // 父会话里那次调度工具调用的 id（agent_invoke / agent_spawn 的 tc.id）。
    // 🔴 midware 据它把子 Agent 的实时流定位到**那张工具卡**上；空 = 不定位（纯 CLI 路径）。
    std::string parent_tool_call_id;
    // 🔴 派生方式（落 subagentlist.launch_kind）：1 = 串行（agent_invoke）/ 2 = 并行（agent_spawn）。
    //    resume 只认并行派生的（串行是阻塞调用，失败由父 Agent 当场看到，不需要重开）。
    int         launch_kind = 0;
    // 🔴 重开血缘（落 subagentlist.resumed_from）：0 = 原始 spawn；>0 = 从那个 subid 重开出来的。
    long long   resumed_from = 0;
};

// 一个子 Agent 的执行结果(收口后回喂给模型)。
struct SubAgentResult {
    long long   subid = 0;            // 子 Agent 标识(subagentlist.subid)
    long long   agent_id = 0;         // 实际执行的 Agent(agentlist.agent_id)
    int         status = kSubAgentCreated;  // 终态:2=完成 3=失败 4=中断
    std::string result;               // 最后一轮正文
    std::string result_summary;       // ≤300 字摘要
    long long   rounds = 0;           // 跑过的轮数
    long long   tool_calls = 0;       // 工具调用次数
    long long   duration_ms = 0;      // 耗时(毫秒)
    std::vector<std::string> files_changed;  // 改动过的文件
    std::string file_changes_xml;     // <changelist> XML 原文(落 subagentlist.file_changes)
    std::string error;                // 失败/中断原因
    // 该子 Agent 各轮的用量口径(落 subagentlist.usage_tokens / performtk / tasksteps)。
    long long   usage_tokens = 0;     // 各轮 token 合计(失败/中断也算已烧掉的成本)
    double      performtk = 0.0;      // 各轮 performtk 的平均值(token/秒)
    long long   failed_rounds = 0;    // 失败轮数(写进 errormsg 的结构化成本段)
    std::string tasksteps;            // 最新一份任务步骤清单(<section tp=tasksteps> 原文)
};

}  // namespace agent::product::subagent
