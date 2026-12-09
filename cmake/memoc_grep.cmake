# memoc_grep.cmake —— 内置内容检索引擎（external/ripgrep 的 Rust crate → memoc_grep.dll）
# 引擎是**运行时动态加载**的 DLL（不是链接期依赖）：C++ 侧用 LoadLibrary 打开，
# 缺 DLL 时工具调用会返回带修复指引的错误，而不是让主程序起不来。
#
# 为什么固定编 release profile（Debug 构建也用它）：
#   Rust 侧只有性能差异（strip 掉符号），没有调试价值；而「按 $Config 切 profile」
#   需要在 add_dependencies 里做配置条件分支（CMake 不支持），徒增复杂度。
#
# cargo 缺失时不阻断构建：find_program 命中不了就跳过本段，运行时工具会明确报
# 「引擎未就绪」，其余功能照常可用。
# ============================================================
set(MEMC_GREP_CRATE "${MEMC_ROOT}/external/ripgrep")
set(MEMC_GREP_DLL_NAME "memoc_grep.dll")
set(MEMC_GREP_DLL_SRC "${MEMC_GREP_CRATE}/target/release/${MEMC_GREP_DLL_NAME}")

find_program(MEMC_CARGO_EXE cargo)

if(MEMC_CARGO_EXE AND EXISTS "${MEMC_GREP_CRATE}/Cargo.toml")
    add_custom_target(memoc_grep_dll
        COMMAND ${CMAKE_COMMAND} -E chdir "${MEMC_GREP_CRATE}"
                ${MEMC_CARGO_EXE} build --release
        COMMENT "cargo build external/ripgrep -> ${MEMC_GREP_DLL_NAME}"
        VERBATIM)
else()
    message(WARNING "未找到 cargo 或 ${MEMC_GREP_CRATE}/Cargo.toml：跳过 ${MEMC_GREP_DLL_NAME} 构建（grep_search 工具会在调用时报「引擎未就绪」）")
endif()

# 把引擎 DLL 挂到某个可执行目标上：先编 Rust 库，再把 DLL 拷到 exe 同目录。
# 参数：tgt = 可执行目标名。
function(agent_deploy_grep_dll tgt)
    if(NOT TARGET memoc_grep_dll)
        return()
    endif()
    add_custom_command(TARGET ${tgt} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MEMC_GREP_DLL_SRC}" "$<TARGET_FILE_DIR:${tgt}>/${MEMC_GREP_DLL_NAME}"
        COMMENT "[${tgt}] copy ${MEMC_GREP_DLL_NAME} next to exe")
    add_dependencies(${tgt} memoc_grep_dll)
endfunction()
