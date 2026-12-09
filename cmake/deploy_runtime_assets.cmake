# deploy_runtime_assets.cmake —— 把运行时资源同步到某个 exe 的产物目录（构建期用 cmake -P 调用）
# 按目录 glob 而不是硬列文件名 ⇒ 新增/改名 agent yaml 不必改 CMake；改了 yaml 不重编也会同步。
# 参数：MEMC_SRC = 源码根；DEST_DIR = 目标 exe 所在目录（资源落在其下的 .memoc/）。

if(NOT MEMC_SRC OR NOT DEST_DIR)
    message(FATAL_ERROR "deploy_runtime_assets.cmake 需要 -DMEMC_SRC=<src 根> 与 -DDEST_DIR=<exe 目录>")
endif()

file(GLOB _agent_yamls "${MEMC_SRC}/.memoc/agent/*.yaml")
if(NOT _agent_yamls)
    message(FATAL_ERROR "源目录没有 agent yaml：${MEMC_SRC}/.memoc/agent/*.yaml")
endif()

file(MAKE_DIRECTORY "${DEST_DIR}/.memoc/agent")
foreach(_src IN LISTS _agent_yamls)
    get_filename_component(_name "${_src}" NAME)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_src}" "${DEST_DIR}/.memoc/agent/${_name}"
        RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "部署 agent yaml 失败：${_name}（目标 ${DEST_DIR}/.memoc/agent/ 可能被占用）")
    endif()
endforeach()

file(MAKE_DIRECTORY "${DEST_DIR}/.memoc/bridge")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${MEMC_SRC}/storage/product/bridge/event_sink/event_to_store.yaml"
        "${DEST_DIR}/.memoc/bridge/event_to_store.yaml"
    RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "部署落库路由表失败：event_to_store.yaml -> ${DEST_DIR}/.memoc/bridge/")
endif()

list(LENGTH _agent_yamls _n)
message(STATUS "runtime assets -> ${DEST_DIR}/.memoc（agent yaml ${_n} 份 + bridge/event_to_store.yaml）")