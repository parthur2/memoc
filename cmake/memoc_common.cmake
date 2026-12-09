# memoc_common.cmake —— 公共变量 + include 兼容 shim + 统一编译口径(agent_apply_flags)
# agent_apply_flags 是全仓唯一的编译口径真源：cxx20 + /utf-8 /EHsc /W3 + NOMINMAX/UNICODE
#   + SDK ucrt 前置 + shim 头 + src/agent + src/utils include 路径。
# ============================================================
# 0. 公共变量
# ============================================================
set(MEMC_ROOT     "${CMAKE_SOURCE_DIR}")                       # 项目根
set(MEMC_SRC      "${MEMC_ROOT}/src")                          # 源码根
set(MEMC_APPS     "${MEMC_SRC}/apps")                          # 可执行入口
set(MEMC_AGENT    "${MEMC_SRC}/agent")                         # lib 树根（core / llm / tools / prompt / dialog / guard）
set(MEMC_UTILS    "${MEMC_SRC}/utils")                         # 通用工具（process / glass / paint + support/ + procgroup_util）

# ---------- agent_apply_flags ----------
# support 头文件以 support/include/support/*.h 形式引用；要解出这种 include，必须把
#   src/utils/ 根加进搜索路径（这样 src/utils/support/include/... 内的头能被解析为
#   support/include/support/...）。
# prepend SDK ucrt 解决 src/utils/process.h 与 MSVC <thread> 隐式
#   #include <process.h> 的 _beginthreadex 冲突。
#
# —— include 兼容 shim：src/utils/support/*.h 位于单层目录，但仍有部分 cpp
#   （含 src/agent/ 下 lib）的 include 写法用老路径
#   `support/include/support/json_mini.h` 等。为不改 src/agent/ 下源码，
#   用 shim 提供兼容解析：
#     ${BINARY_DIR}/shim/support/include/support/<name>.h   <- src/utils/support/<name>.h
# 🔴 2026-10-19：旧树删除后，`tools/tools.h` 与 `mcp/include/mcp/*` 两组 shim
#   已无消费者（infra 侧全部改成 infra/… 内部路径），一并撤掉。
set(MEMC_SHIM_DIR "${CMAKE_BINARY_DIR}/shim")

# 🔴 复制时机 = **configure 期 file(COPY_FILE)**（不是 build 期 add_custom_command）。
#
#   现实现：configure 期无条件 COPY_FILE(... ONLY_IF_DIFFERENT)。本仓库两个构建入口
#   （scripts/build.ps1、tmp/p1_build.py）**每次都会先跑 cmake -S -B**，所以复制必然发生。
#   `memo_shim` 保留为**空 custom target**（见下方 add_custom_target），
#   让 agent_apply_flags() 里的 add_dependencies(${tgt} memo_shim) 继续成立。
#
#   ⚠️ 已知边界：单独跑 `cmake --build`（不先 configure）**不会**刷新 shim。
#      改过 src/agent/** 或 src/utils/support/** 的头文件后，请走 scripts/build.ps1
#      或 tmp/p1_build.py（两者都会先 configure），不要绕过它们直接 cmake --build。
file(MAKE_DIRECTORY
    "${MEMC_SHIM_DIR}/support/include/support")
function(memo_shim_copy _src _dst_rel)
    file(COPY_FILE "${_src}" "${MEMC_SHIM_DIR}/${_dst_rel}" ONLY_IF_DIFFERENT)
endfunction()
memo_shim_copy("${MEMC_UTILS}/support/args.h"          "support/include/support/args.h")
memo_shim_copy("${MEMC_UTILS}/support/http_client.h"   "support/include/support/http_client.h")
memo_shim_copy("${MEMC_UTILS}/support/json_mini.h"     "support/include/support/json_mini.h")
memo_shim_copy("${MEMC_UTILS}/support/settings.h"      "support/include/support/settings.h")
memo_shim_copy("${MEMC_UTILS}/support/yaml_mini.h"     "support/include/support/yaml_mini.h")

# `memo_shim` 保留为**空 custom target**：上面 5 个文件已在 configure 期全部就位
# （5 个 COPY_FILE），所以这里没有任何 DEPENDS 要跟踪。
# 它存在的唯一理由是让 agent_apply_flags() 里的
#     add_dependencies(${tgt} memo_shim)
# 继续成立（否则 configure 期会因为未知 target 直接失败）。
add_custom_target(memo_shim)

function(agent_apply_flags tgt)
    set(_sdk_ucrt "")
    if(WIN32 AND DEFINED CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION AND NOT CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION STREQUAL "")
        set(_sdk_ver "${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
        foreach(_cand
                "C:/Program Files (x86)/Windows Kits/10/Include/${_sdk_ver}/ucrt"
                "C:/Program Files/Windows Kits/10/Include/${_sdk_ver}/ucrt")
            if(IS_DIRECTORY "${_cand}" AND EXISTS "${_cand}/process.h")
                set(_sdk_ucrt "${_cand}")
                break()
            endif()
        endforeach()
    endif()
    message(STATUS "[agent_apply_flags ${tgt}] SDK ucrt = '${_sdk_ucrt}' (CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION='${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}')")
    if(_sdk_ucrt)
        target_include_directories(${tgt} PUBLIC
            "${_sdk_ucrt}"
            "${MEMC_AGENT}"
            "${MEMC_UTILS}"
            "${MEMC_SHIM_DIR}")
    else()
        target_include_directories(${tgt} PUBLIC
            "${MEMC_AGENT}"
            "${MEMC_UTILS}"
            "${MEMC_SHIM_DIR}")
    endif()
    # shim target 必须在被依赖的 lib 之前构造，且被任何 #include shim 路径的
    # 依赖者 add_dependencies 引入，否则 ninja/vs 会先去 include shim 目录失败。
    add_dependencies(${tgt} memo_shim)
    target_compile_features(${tgt} PUBLIC cxx_std_20)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /utf-8 /EHsc /W3)
        target_compile_definitions(${tgt} PRIVATE NOMINMAX UNICODE _UNICODE)
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra)
    endif()
endfunction()
