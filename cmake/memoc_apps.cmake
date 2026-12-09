# memoc_apps.cmake —— apps 可执行入口(agent_cli / ag) + 运行时资源部署
# 运行时资源必须随 target 部署：缺 event_to_store.yaml ⇒ 落库事件全退化成 oplog 告警。
# ============================================================
# 2. apps 可执行入口（src/apps/ 下除 memoc 以外各成 exe：ag / agent_cli）
# ============================================================

# 运行时资源部署：落库路由表 + agent 定义 yaml（全部 .memoc/agent/*.yaml，按目录 glob）
#   部署脚本 = cmake/deploy_runtime_assets.cmake（构建期 -P 执行），清单不写死 ⇒ 新增 agent 不必改本文件。
# 🔴 挂在 target 的依赖上，不用 POST_BUILD：POST_BUILD 只在重新链接时触发，
#   改了 yaml 却没改代码 ⇒ 产物目录里一直是旧 prompt（排查时看着像改的东西没生效）。
function(agent_deploy_runtime_assets tgt)
    add_custom_target(${tgt}_runtime_assets
        COMMAND ${CMAKE_COMMAND}
            "-DMEMC_SRC=${MEMC_SRC}"
            "-DDEST_DIR=$<TARGET_FILE_DIR:${tgt}>"
            -P "${MEMC_ROOT}/cmake/deploy_runtime_assets.cmake"
        COMMENT "[${tgt}] sync runtime assets (.memoc/agent/*.yaml + bridge/event_to_store.yaml)"
        VERBATIM)
    add_dependencies(${tgt} ${tgt}_runtime_assets)
endfunction()

# CLI 真实 LLM 对话（逻辑在 agent_product 业务层）
# agent_cli: 新 Agent 架构（agent_infra 基础层 + agent_product 业务层）
#   只支持 one-shot + stdin-loop；TUI / record 路径已随 apps 精简删除。
add_executable(agent_cli
    ${MEMC_APPS}/agent_cli.cpp
    ${MEMC_APPS}/agent_cli_env.cpp
    ${MEMC_APPS}/agent_cli_config.cpp
    ${MEMC_APPS}/agent_cli_toastlog.cpp)
agent_apply_flags(agent_cli)
target_link_libraries(agent_cli PRIVATE agent_product storage_product_bridge agent_infra memoc_util)
agent_deploy_runtime_assets(agent_cli)
agent_deploy_grep_dll(agent_cli)

# 🔴 v?.?.? 2026-10-19 删 5 个 secondary executable(精简 apps):
#   agent_test / agent_new / agent_smoke / memoc-tui / mcp_server
#   主开发方向 = memoc (target 改名见 §3);ag / agent_cli 保留

# ag：轻量壳（读 registry.db 模型库 → 调用 agent_cli.exe）
# 🔴 必须链 agent_storage：ag 要读 registry.db 的 providers/models 取默认模型
#    （v1.14.0 settings.json 删除后，模型库是唯一真源）。它自带 sqlite3 依赖。
# 🔴 v1.16.x：ag.cpp 走 midware::Store + applyModelCatalogToSettings（适配层），需要
#    agent_storage 提供的 midware_storage_*.cpp（midware::Store 单例 + paths/storageRoot）。
add_executable(ag ${MEMC_APPS}/ag.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_core.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_registry.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_provider.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_config.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_session.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_message.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_log.cpp
                    ${MEMC_SRC}/midware/_util/midware_storage_settings.cpp
                    ${MEMC_SRC}/midware/_util/session_config.cpp)
agent_apply_flags(ag)
# memoc_proc：ag 要跨平台起 agent_cli 子进程（proc::StartU8 + 等退出），
#   自身目录走 plat::ExeDir ⇒ 由 memoc_proc 传递链接 memoc_platform（plat:: 唯一实现）。
target_link_libraries(ag PRIVATE agent_support memoc_util memoc_proc agent_storage
                                  storage_model_bridge storage_product_register storage_product_project storage_product_bridge)
agent_deploy_runtime_assets(ag)

