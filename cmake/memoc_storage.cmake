# memoc_storage.cmake —— storage 三层静态库(model / product / facade)
# agent_storage = db + model/entity + model/schema；model 层按库种拆 3 个子库；
#   product 层拆 register / project / bridge(facade 唯一对外入口)。
# ============================================================
# 1. agent_* 静态库（apps 入口与主程序 memoc 共享的依赖）
# ============================================================

# ---- 模块⑤ util：跨层公共工具（字符/编码、warn 落盘、路径、变更文件过滤）----
# 放在 src/utils/support/ 而非 src/agent/ 下：storage / midware / platform 都要用，
# 挂 agent 前缀会造成底层反向依赖上层。四个 TU 按职责切分，命名空间统一 memoc::util。
add_library(memoc_util STATIC
    ${MEMC_UTILS}/support/text_util.cpp
    ${MEMC_UTILS}/support/warn_log.cpp
    ${MEMC_UTILS}/support/path_util.cpp
    ${MEMC_UTILS}/support/base64.cpp
    ${MEMC_UTILS}/support/path_filter.cpp
    ${MEMC_UTILS}/support/os_util.cpp
    ${MEMC_UTILS}/support/section_text.cpp
    ${MEMC_UTILS}/support/fail_cost.cpp
    ${MEMC_UTILS}/support/error_detail.cpp
    ${MEMC_UTILS}/support/thread_guard.cpp
    ${MEMC_UTILS}/support/protocol_tag_filter.cpp
    ${MEMC_UTILS}/support/file_change_tracker.cpp
    ${MEMC_UTILS}/support/file_trash.cpp
    ${MEMC_UTILS}/support/json_path.cpp)
agent_apply_flags(memoc_util)
# midware chat: agent_chat.cpp 编译进 agent_product (Storage::instance() + Agent::instance())

# ---- 模块⑤-a ws：WebSocket 传输协议（独立模块，零业务依赖）----
# 落位 src/utils/ws/（与 support/ 平级）：2026-10-25 从 src/midware/http/ws/ 抽出。
# 独立成库的理由：ws 是纯协议实现（RFC 6455 帧编解码 + 握手 + 事件信封 + 续传缓冲），
#   不含任何业务/存储依赖 ⇒ ① 可单独编译、单独单测（test/scripts/ws_frame|ws_proto|ws_stream）；
#   ② 边界闸门 G4「ws 不得 include storage/agent/midware」有可执行载体；
#   ③ midware 只保留「接洽层」（http_events*：upgrade + 帧收发 + sid 订阅）。
# ⚠️ 本库与 SRC_CORE 的 GLOB 互斥：Windows 侧 SRC_CORE 扫 src/utils/*.cpp 会把这里扫进去，
#    故 memoc_platform_sources.cmake 里必须同时 FILTER 掉 /utils/ws/，否则 LNK2005 重定义。
add_library(memoc_ws STATIC
    ${MEMC_UTILS}/ws/ws_frame.cpp
    ${MEMC_UTILS}/ws/ws_handshake.cpp
    ${MEMC_UTILS}/ws/ws_stream.cpp)
agent_apply_flags(memoc_ws)
target_include_directories(memoc_ws PUBLIC "${MEMC_SRC}")

# ---- 模块⑤-b platform：plat:: 平台原语唯一实现（进程树 / 管道 / 路径 / 日志）----
# 独立成库的原因：plat::ExeDir 由 apps（ag）与 process_posix 共用；旧做法把它塞进主程序
#   源列表 ⇒ Windows 侧 ag 没有符号来源（LNK2019：ExeDir@plat）。收成公共库后谁用谁链。
# 按平台只编一个 TU：Windows = platform_win.cpp，POSIX = platform_linux.cpp。
# platform_win.cpp 的环境块构造在 agent_support（buildWinEnvBlock）⇒ 本库依赖它。
if(WIN32)
    set(MEMC_PLAT_SOURCES "${MEMC_UTILS}/platform/platform_win.cpp")
else()
    set(MEMC_PLAT_SOURCES "${MEMC_UTILS}/platform/platform_linux.cpp")
endif()
add_library(memoc_platform STATIC ${MEMC_PLAT_SOURCES})
agent_apply_flags(memoc_platform)
target_link_libraries(memoc_platform PUBLIC memoc_util agent_support)

# ---- 模块⑤-c proc：通用子进程管理（Job/进程组 + 管道 + 监控 + 退出回调）----
# 独立成库的原因：agent_infra 的 builtin 工具（proc_run/proc_kill/proc_status）
# 与 memoc 主程序都要用 proc::Start；同一 TU 若同时进主程序与静态库 → LNK2005 重定义。
# procgroup_util.cpp 与 process 实现同进本库（后者 include 前者）。
# process 按平台拆两个 TU（process_win.cpp / process_posix.cpp），构建时**只编当前平台那个**
# —— 不靠 #ifdef 包裹，编错平台会直接报错，不会静默编出一个空 TU。
# POSIX 侧 process_posix.cpp 走 plat:: 调 OS 原语 ⇒ 链 memoc_platform（⑤-b）取符号。
if(WIN32)
    set(MEMC_PROC_SOURCES "${MEMC_UTILS}/process_win.cpp")
else()
    set(MEMC_PROC_SOURCES "${MEMC_UTILS}/process_posix.cpp")
endif()
add_library(memoc_proc STATIC
    ${MEMC_PROC_SOURCES}
    ${MEMC_UTILS}/procgroup_util.cpp)
agent_apply_flags(memoc_proc)
target_link_libraries(memoc_proc PUBLIC memoc_util memoc_platform)

# ---- 模块⑥ support：HTTP 客户端 ----
# json_mini.h header-only；http_client 需 Winsock（Windows），并复用 memoc_util 的 warn 落盘。
# 可选 OpenSSL：找到则启用 https（AGENT_HAVE_SSL）；找不到则仅 http 明文。
# 🔴 传输层（http_transport）单独成 TU：socket / TLS / 响应头 / chunked 解码被
#    整包请求（http_client）与流式下载（http_stream）共用 —— 两套超时与 TLS 口径必打架。
add_library(agent_support STATIC
    ${MEMC_UTILS}/support/http_transport.cpp
    ${MEMC_UTILS}/support/http_client.cpp
    ${MEMC_UTILS}/support/http_stream.cpp
    ${MEMC_UTILS}/support/win_env_block.cpp
    ${MEMC_UTILS}/support/ssl_root_certs.cpp)
agent_apply_flags(agent_support)
target_link_libraries(agent_support PUBLIC memoc_util)
if(MSVC)
    # crypt32：Windows 系统根证书库（ssl_root_certs 装载信任链用）
    target_link_libraries(agent_support PUBLIC ws2_32 crypt32)
endif()
find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
    target_compile_definitions(agent_support PRIVATE AGENT_HAVE_SSL)
    target_link_libraries(agent_support PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    message(STATUS "agent: OpenSSL found — HTTPS enabled")
else()
    message(STATUS "agent: OpenSSL not found — HTTPS disabled (http only)")
endif()

# 🔴 v?.?.? 2026-10-19 删旧架构 5 个静态库（agent_guard / agent_core / agent_llm /
#   agent_mcp / agent_dialog）：旧树 src/agent/{core,llm,tools,prompt}/ 已整树 git rm。
#   核验依据：memoc 主程序的 TU（src/window + src/ui + src/apps + src/utils）
#   对旧架构符号引用数 = 0；midware 侧也早已收敛到 0。
#   唯一真源 = src/agent/infra/（基础层）+ src/agent/product/（业务层）。

# 🔴 v?.?.? 2026-10-19 删 tui 模块 + agent_tui lib:
#   整个 src/apps/tui/ 目录(34 文件)git rm;fTXUI third_party 不再引入;
#   留下 ag / agent_cli / memoc 三个 apps TU(ag 与 memoc 互不依赖 lib 边界)。

# ---- 模块⑥ apps：apps TU 各成 exe（no shared lib）----
# 🔴 v?.?.? 2026-10-19 删除 agent_apps lib:
#   apps/dialog_host.{h,cpp} 被 git rm;该 lib 仅 agent_test 间接链,无其他 caller,删之。

# ---- 模块⑪ storage: 仅保留新 storage ----
# v?.?.?(2026-10-19)删旧 storage: src/storage_old/ 整体删除,旧 agent_storage_old lib 不再构建。
# 历史轨迹见 commit:
#   287c04e feat(storage): bridge/midware_api/ midware 完整接入新 storage
#   94eedd6 feat(storage): bridge/agent_api/ agent 业务侧门面
#   86500ee feat(storage): bridge/bootstrap/ 注册表/项目/配置装配
#   9c17d9f feat(apps): ag/tui 从 storage_old 迁到 midware 适配层 + actions.cpp cid→sid 修复
#   31d4df3 fix(midware): 父 agent 补完 Worker-7 残留同步问题 + 适配层补 paths helper
# 所有 TU(ag / agent_cli / memoc)统一走 midware::Store 适配层 + 新 Storage facade。
# vendored SQLite: 与 ftxui 同构放在 third_party 下
add_subdirectory(${MEMC_UTILS}/third_party/sqlite3 ${CMAKE_BINARY_DIR}/sqlite3)

# 新 storage: 三层架构 (db / model / product) + DbManager 单例 + Store facade
# include 路径: storage/xxx.h
# agent_storage 仅含 db/ + model/entity/ + model/schema/（不变量与业务无关的基础设施）
# model 层（10 个 Model）按数据库种类拆为 3 个子库:register/project/bridge,经 storage_model_bridge 透传。
# product 层: register（注册表 store + paths）/ project（项目级 store）/ bridge（facade）,
#   通过 PUBLIC/PRIVATE 链 storage_model_bridge 取得 model 层 + agent_storage 取得 db/entity/schema。
add_library(agent_storage STATIC
    ${MEMC_SRC}/storage/db/infra/infra.cpp
    ${MEMC_SRC}/storage/db/infra/stmt.cpp
    ${MEMC_SRC}/storage/db/infra/txn.cpp
    ${MEMC_SRC}/storage/db/infra/exec.cpp
    ${MEMC_SRC}/storage/db/conn/reader_pool.cpp
    ${MEMC_SRC}/storage/db/conn/writer_conn.cpp
    ${MEMC_SRC}/storage/db/batch/batch_writer.cpp
    ${MEMC_SRC}/storage/db/routing/pid_ws_map.cpp
    ${MEMC_SRC}/storage/db/db_types.cpp
    ${MEMC_SRC}/storage/db/db.cpp
    ${MEMC_SRC}/storage/db/db_query.cpp
    ${MEMC_SRC}/storage/db/db_write.cpp
    ${MEMC_SRC}/storage/db/db_transaction.cpp
    ${MEMC_SRC}/storage/db/db_manager.cpp
    ${MEMC_SRC}/storage/model/entity/workspace.cpp
    ${MEMC_SRC}/storage/model/entity/agent.cpp
    ${MEMC_SRC}/storage/model/entity/toast_log.cpp
    ${MEMC_SRC}/storage/model/entity/project.cpp
    ${MEMC_SRC}/storage/model/entity/project_table.cpp
    ${MEMC_SRC}/storage/model/entity/provider.cpp
    ${MEMC_SRC}/storage/model/entity/session.cpp
    ${MEMC_SRC}/storage/model/entity/message.cpp
    ${MEMC_SRC}/storage/model/entity/message_queue.cpp
    ${MEMC_SRC}/storage/model/entity/round.cpp
    ${MEMC_SRC}/storage/model/entity/tool_call.cpp
    ${MEMC_SRC}/storage/model/entity/op_log.cpp
    ${MEMC_SRC}/storage/model/entity/config.cpp)
agent_apply_flags(agent_storage)
target_include_directories(agent_storage PUBLIC "${MEMC_SRC}")
target_link_libraries(agent_storage PUBLIC sqlite3)
target_link_libraries(agent_storage PRIVATE memoc_util)

# model/register —— registry.db 上 7 个 Model(workspace/project/provider/config/meta/agent/toast_log) 静态库。
# 内部 include 走短路径 `${MEMC_SRC}/storage/model/register`(cpp 引用 sibling 子目录头),
# 对外头文件以全路径 `storage/model/register/...` 暴露。
add_library(storage_model_register STATIC
    ${MEMC_SRC}/storage/model/register/workspace/workspace_model.cpp
    ${MEMC_SRC}/storage/model/register/agent/agent_model.cpp
    ${MEMC_SRC}/storage/model/register/project/project_model.cpp
    ${MEMC_SRC}/storage/model/register/provider/provider_model.cpp
    ${MEMC_SRC}/storage/model/register/config/config_model.cpp
    ${MEMC_SRC}/storage/model/register/meta/meta_model.cpp
    ${MEMC_SRC}/storage/model/register/toast_log/toast_log_model.cpp)
agent_apply_flags(storage_model_register)
target_include_directories(storage_model_register PUBLIC
    "${MEMC_SRC}" "${MEMC_SRC}/storage/model/register")
target_link_libraries(storage_model_register PUBLIC agent_storage)

# model/project —— project.db 上 8 个 Model(session/message/round/tool_call/op_log/subagent/project_table/message_queue)
#                    + 2 个跨表读模型(log_read/tree_read) 静态库。
add_library(storage_model_project STATIC
    ${MEMC_SRC}/storage/model/project/session/session_model.cpp
    ${MEMC_SRC}/storage/model/project/message/message_model.cpp
    ${MEMC_SRC}/storage/model/project/message_queue/message_queue_model.cpp
    ${MEMC_SRC}/storage/model/project/round/round_model.cpp
    ${MEMC_SRC}/storage/model/project/tool_call/tool_call_model.cpp
    ${MEMC_SRC}/storage/model/project/op_log/op_log_model.cpp
    ${MEMC_SRC}/storage/model/project/subagent/subagent_model.cpp
    ${MEMC_SRC}/storage/model/project/project/project_table_model.cpp
    ${MEMC_SRC}/storage/model/read_model/log_read_model.cpp
    ${MEMC_SRC}/storage/model/read_model/tree_read_model.cpp)
agent_apply_flags(storage_model_project)
target_include_directories(storage_model_project PUBLIC
    "${MEMC_SRC}" "${MEMC_SRC}/storage/model/project" "${MEMC_SRC}/storage/model")
target_link_libraries(storage_model_project PUBLIC agent_storage)

# model/bridge —— ModelManager + RegisterModels + ProjectModels 静态库。
# ModelManager 持有 2 个 sub-manager,sub-manager 各持有 4/6 个 Model。
# PUBLIC 链 storage_model_register/project + agent_storage:Model 类型对下游透明。
add_library(storage_model_bridge STATIC
    ${MEMC_SRC}/storage/model/manager/model_manager.cpp
    ${MEMC_SRC}/storage/model/manager/register_models.cpp
    ${MEMC_SRC}/storage/model/manager/project_models.cpp)
agent_apply_flags(storage_model_bridge)
target_include_directories(storage_model_bridge PUBLIC
    "${MEMC_SRC}"
    "${MEMC_SRC}/storage/model"
    "${MEMC_SRC}/storage/model/manager")
target_link_libraries(storage_model_bridge PUBLIC storage_model_register storage_model_project agent_storage)

# product/register —— 注册表 store 集合（paths 迁移 + workspace/project/provider/config/meta/agent/toast_log 7 个 store）
# 内部 include 走短路径 `${MEMC_SRC}/storage/product/register`,对外头文件仍以全路径 `storage/product/register/...` 暴露。
# PUBLIC 链 storage_model_bridge + agent_storage:db/model 头文件沿传递闭包透传。
add_library(storage_product_register STATIC
    ${MEMC_SRC}/storage/product/register/paths/paths.cpp
    ${MEMC_SRC}/storage/product/register/workspace/workspace_store.cpp
    ${MEMC_SRC}/storage/product/register/agent/agent_store.cpp
    ${MEMC_SRC}/storage/product/register/project/project_store.cpp
    ${MEMC_SRC}/storage/product/register/provider/provider_store.cpp
    ${MEMC_SRC}/storage/product/register/config/config_store.cpp
    ${MEMC_SRC}/storage/product/register/meta/meta_store.cpp
    ${MEMC_SRC}/storage/product/register/toast_log/toast_log_store.cpp)
agent_apply_flags(storage_product_register)
target_include_directories(storage_product_register PUBLIC "${MEMC_SRC}" "${MEMC_SRC}/storage/product/register")
target_link_libraries(storage_product_register PRIVATE agent_storage storage_model_bridge)

# product/project —— 项目级 store 集合（8 个 per-project store,含新建 project_table/message_queue）
add_library(storage_product_project STATIC
    ${MEMC_SRC}/storage/product/project/session/session_store.cpp
    ${MEMC_SRC}/storage/product/project/message/message_store.cpp
    ${MEMC_SRC}/storage/product/project/message_queue/message_queue_store.cpp
    ${MEMC_SRC}/storage/product/project/round/round_store.cpp
    ${MEMC_SRC}/storage/product/project/tool_call/tool_call_store.cpp
    ${MEMC_SRC}/storage/product/project/op_log/op_log_store.cpp
    ${MEMC_SRC}/storage/product/project/subagent/subagent_store.cpp
    ${MEMC_SRC}/storage/product/project/project/project_store.cpp)
agent_apply_flags(storage_product_project)
target_include_directories(storage_product_project PUBLIC "${MEMC_SRC}" "${MEMC_SRC}/storage/product/project")
target_link_libraries(storage_product_project PRIVATE agent_storage storage_model_bridge)

# product/bridge —— facade 层（Storage 单例），唯一对外公共入口
# PUBLIC 链 register/project/storage_model_bridge/agent_storage:业务方只链 bridge,db/model 头文件沿传递闭包透传。
add_library(storage_product_bridge STATIC
    ${MEMC_SRC}/storage/product/bridge/facade/storage.cpp
    ${MEMC_SRC}/storage/product/bridge/event_sink/storage_event_sink.cpp
    ${MEMC_SRC}/storage/product/bridge/event_sink/storage_event_sink_load.cpp
    ${MEMC_SRC}/storage/product/bridge/event_sink/db_degrade_log.cpp
    ${MEMC_SRC}/storage/product/bridge/bootstrap/registry_bootstrap.cpp
    ${MEMC_SRC}/storage/product/bridge/bootstrap/project_locator.cpp
    ${MEMC_SRC}/storage/product/bridge/config_provider.cpp
    ${MEMC_SRC}/storage/product/bridge/web_config_loader.cpp
    ${MEMC_SRC}/storage/product/bridge/tool_config_loader.cpp
    ${MEMC_SRC}/storage/product/bridge/agent_api/round_persister.cpp
    ${MEMC_SRC}/storage/product/bridge/agent_api/session_lifecycle.cpp
    ${MEMC_SRC}/storage/product/bridge/agent_api/history_loader.cpp
    ${MEMC_SRC}/storage/product/bridge/midware_api/project_list_api.cpp
    ${MEMC_SRC}/storage/product/bridge/midware_api/config_crud_api.cpp
    ${MEMC_SRC}/storage/product/bridge/midware_api/chat_query_api.cpp
    ${MEMC_SRC}/storage/product/bridge/midware_api/project_table_api.cpp)
agent_apply_flags(storage_product_bridge)
target_include_directories(storage_product_bridge PUBLIC "${MEMC_SRC}" "${MEMC_SRC}/storage/product/bridge")
target_link_libraries(storage_product_bridge PUBLIC storage_product_register storage_product_project agent_storage storage_model_bridge)

