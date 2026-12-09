# memoc_agent.cmake —— src/agent/ 两层架构(infra 基础层 + product 业务层)
# 边界规则：product → infra 单向；infra 内部 Manager 不互相调(走 Infra 总入口)。
# ============================================================
# 1.5 新 src/agent/ 两层架构(infra 基础层 + product 业务层)
# ============================================================
# infra 层: 不依赖业务的所有底层能力(LLM/HTTP/Stream/MCP/Tools/Guard/Prompt)
# product 层: 业务编排(Core/Round/Dialog/Prompt) + EventBus + Agent 总入口
# 边界规则: product → infra 单向,infra 内部 Manager 不互相调
# infra 接入新 storage(原 v8),product 业务事件通过 AgentEventBus 解耦

# ---- 模块⑦ infra: 基础层 ----
add_library(agent_infra STATIC
    ${MEMC_AGENT}/infra/infra.cpp
    ${MEMC_AGENT}/infra/llm/llm_manager.cpp
    ${MEMC_AGENT}/infra/llm/llm_error_policy.cpp
    ${MEMC_AGENT}/infra/llm/llm_error_cause.cpp
    ${MEMC_AGENT}/infra/llm/model_profile/model_profile.cpp
    ${MEMC_AGENT}/infra/http/http_manager.cpp
    ${MEMC_AGENT}/infra/stream/stream_manager.cpp
    ${MEMC_AGENT}/infra/tool/toolsmanager/tools_manager.cpp
    ${MEMC_AGENT}/infra/tool/toolsmanager/tool_registry.cpp
    ${MEMC_AGENT}/infra/tool/toolsmanager/tool_args.cpp
    ${MEMC_AGENT}/infra/tool/toolsmanager/tool_desc_policy.cpp
    ${MEMC_AGENT}/infra/tool/toolsmanager/tool_notes.cpp
    ${MEMC_AGENT}/infra/tool/toolsmanager/tool_prompt.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_read/file_read.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_read/file_kind.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_write/file_write.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_edit/file_edit.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_dir/file_dir.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_delete/file_delete.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_move/file_move.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_dir/dir_format.cpp
    ${MEMC_AGENT}/infra/tool/builtin/file_dir/dir_scan.cpp
    ${MEMC_AGENT}/infra/tool/builtin/shell/shell.cpp
    ${MEMC_AGENT}/infra/tool/builtin/sleep/sleep.cpp
    ${MEMC_AGENT}/infra/tool/builtin/grep_search/grep_search.cpp
    ${MEMC_AGENT}/infra/tool/builtin/grep_search/grep_cache.cpp
    ${MEMC_AGENT}/infra/tool/builtin/grep_read/grep_read.cpp
    ${MEMC_AGENT}/infra/tool/builtin/skill/skill.cpp
    ${MEMC_AGENT}/infra/tool/builtin/proc/proc.cpp
    ${MEMC_AGENT}/infra/tool/builtin/proc/proc_defs.cpp
    ${MEMC_AGENT}/infra/tool/builtin/proc/proc_slot.cpp
    ${MEMC_AGENT}/infra/tool/builtin/web_search/web_search.cpp
    ${MEMC_AGENT}/infra/tool/builtin/web_search/web_exec.cpp
    ${MEMC_AGENT}/infra/tool/builtin/web_search/web_request.cpp
    ${MEMC_AGENT}/infra/tool/builtin/web_search/web_parse.cpp
    ${MEMC_AGENT}/infra/tool/builtin/web_search/web_text.cpp
    ${MEMC_AGENT}/infra/tool/builtin/web_search/web_url.cpp
    ${MEMC_AGENT}/infra/tool/builtin/web_search/web_guard.cpp
    ${MEMC_AGENT}/infra/tool/mcp/mcp_client.cpp
    ${MEMC_AGENT}/infra/tool/mcp/mcp_manager.cpp
    ${MEMC_AGENT}/infra/guard/guard_manager.cpp
    ${MEMC_AGENT}/infra/guard/agent_guard_impl.cpp
    ${MEMC_AGENT}/infra/prompt/prompt_manager.cpp
    ${MEMC_AGENT}/infra/prompt/prompt.cpp
    ${MEMC_AGENT}/infra/prompt/message_text.cpp
    ${MEMC_AGENT}/infra/prompt/agent.cpp
    ${MEMC_AGENT}/infra/prompt/history_budget.cpp
    ${MEMC_AGENT}/infra/skill/skill_store.cpp
    ${MEMC_AGENT}/infra/skill/skill_slug.cpp
    ${MEMC_AGENT}/infra/skill/skill_search.cpp
    ${MEMC_AGENT}/infra/entity/web_config.cpp
    ${MEMC_AGENT}/infra/llm/llm_log.cpp
    ${MEMC_AGENT}/infra/llm/tool_text.cpp)
agent_apply_flags(agent_infra)
# include 根: ${MEMC_AGENT} (让 #include "infra/xxx.h" 能解)
target_include_directories(agent_infra PUBLIC "${MEMC_AGENT}")
# 🔴 storage_product_register：infra/skill 的技能目录走 paths::storageRoot()（唯一真源）⇒ 必须链上；
#    公开链 ⇒ 所有下游（主程序 / 各测试 target）自动带上，不会再冒 LNK2019。
target_link_libraries(agent_infra PUBLIC agent_storage agent_support memoc_proc storage_product_register)
target_link_libraries(agent_infra PRIVATE memoc_util)

# ---- 模块⑦b internal: 内部机制层(独立于用户会话的功能性 LLM 对话) ----
# 依赖方向: infra ← internal ← product（单向向下）。
# 内部机制 = 不面向用户、但要调 LLM 的功能（上下文压缩 / 以后还会有别的）：
#   写好各自的 yaml(prompt + 参数) → 内部执行器调一次 LLM → 拿结果做该机制自己的事。
# 与会话业务分开写：会话逻辑(product)只在"什么时候触发"上调用 internal。
add_library(agent_internal STATIC
    ${MEMC_AGENT}/internal/internal_loader.cpp
    ${MEMC_AGENT}/internal/internal_registry.cpp
    ${MEMC_AGENT}/internal/internal_task.cpp
    ${MEMC_AGENT}/internal/compress/compress_policy.cpp
    ${MEMC_AGENT}/internal/compress/compress_run.cpp
    ${MEMC_AGENT}/internal/compress/compress_lab.cpp)
agent_apply_flags(agent_internal)
target_include_directories(agent_internal PUBLIC "${MEMC_AGENT}")
target_link_libraries(agent_internal PUBLIC agent_infra)
target_link_libraries(agent_internal PRIVATE memoc_util)

# ---- 模块⑧ product: 业务层(Agent 总入口 + 业务编排 + EventBus) ----
add_library(agent_product STATIC
    ${MEMC_AGENT}/product/agent.cpp
    ${MEMC_AGENT}/product/agent_registry.cpp
    ${MEMC_AGENT}/product/session/session.cpp
    ${MEMC_AGENT}/product/event/agent_event_bus.cpp
    ${MEMC_AGENT}/product/core/core.cpp
    ${MEMC_AGENT}/product/round/round.cpp
    ${MEMC_AGENT}/product/round/round_exec.cpp
    ${MEMC_AGENT}/product/round/round_tool.cpp
    ${MEMC_AGENT}/product/round/round_publish.cpp
    ${MEMC_AGENT}/product/round/round_usage.cpp
    ${MEMC_AGENT}/product/round/completion_judge.cpp
    ${MEMC_AGENT}/product/round/round_guard.cpp
    ${MEMC_AGENT}/product/round/think_timeout.cpp
    ${MEMC_AGENT}/product/dialog/dialog.cpp
    ${MEMC_AGENT}/product/dialog/dialog_session.cpp
    ${MEMC_AGENT}/product/prompt/prompt.cpp
    ${MEMC_AGENT}/product/support/error_oplog.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_registry.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_tracker.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_history.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_resume.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_reopen.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_runner.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_tools.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_cancel.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_query.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_stream.cpp
    ${MEMC_AGENT}/product/subagent/sub_agent_forward.cpp
    ${MEMC_SRC}/midware/_util/midware_util.cpp
    ${MEMC_SRC}/midware/chat/agent_chat.cpp)
agent_apply_flags(agent_product)
target_include_directories(agent_product PUBLIC "${MEMC_AGENT}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
# 业务层用 facade：链 storage_product_bridge（含 db/model 透传），不再直链 agent_storage
target_link_libraries(agent_product PUBLIC agent_infra agent_internal storage_product_bridge)
target_link_libraries(agent_product PRIVATE memoc_util)

# 边界检查: agent_product 严禁 include infra 内部头(只能 include infra/infra.h)
#           agent_internal 严禁 include product 任何头(内部机制不依赖会话业务)
# 由 scripts/check_infra_boundary.py 在 L2 一键链强制（scripts/test_memoc_l2.ps1）

