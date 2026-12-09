// infra/entity/log_paths.h —— 日志路径实体(per-session 注入到 ctx)
// 新架构：midware 在 chat_start 装配期把 <exeDir>/logs/<sid>/ 下的日志文件路径灌进
// ctx.log_paths；LlmManager dump 请求/响应/chunk 时按 ctx 路由。
#pragma once

#include <string>

namespace agent::infra {

struct AgentLogPaths {
    std::string llm_trace;        // LLM 入口/出口总览(每次 runSession 一行)
    std::string llm_request;      // LLM 请求体(完整 JSON)
    std::string llm_response;     // LLM 响应体(完整 JSON)
    std::string llm_tool;         // 工具调用记录
    std::string llm_mcp;          // MCP 客户端日志
    std::string llm_content;      // 内容流(content deltas)
    std::string llm_msg;          // 消息级(per round summary)
    std::string guard_log;        // 循环检测守卫日志
    std::string warn_log;         // 业务 warn 行
    std::string llmlog_dir;       // 日志根目录(per-session 子目录)

    bool hasAny() const {
        return !llm_trace.empty() || !llm_request.empty() || !llm_response.empty() ||
               !llm_tool.empty() || !llm_mcp.empty() || !llm_content.empty() ||
               !llm_msg.empty() || !guard_log.empty() || !warn_log.empty() ||
               !llmlog_dir.empty();
    }
};

}  // namespace agent::infra
