# memoc 跨平台统一构建（CMake）—— 主编排：公共变量 + 各构建段的 include。
# 各段的源文件清单与 target 定义在 cmake/*.cmake（拆分原因：单文件超 30KB 红线）。
# include() 与主文件同作用域 ⇒ 变量/函数/target 全共享，拆分是纯文本搬迁、零语义变化。
#
# 需要 C：vendored SQLite 的 sqlite3.c 是 C 源文件（不启用 C 语言时 CMake 会拒绝编译它）。
# 本仓库其余源文件全是 C++，启用 C 不改变任何既有目标的行为。

cmake_minimum_required(VERSION 3.20)

project(memoc LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)   # RC 资源编译器仅 Windows
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(WIN32)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # /MT 静态运行时，与 build.ps1 一致
endif()


# ---------- 各构建段（详见 cmake/*.cmake 头注） ----------
include(cmake/memoc_common.cmake)        # 公共变量 + shim + agent_apply_flags
include(cmake/memoc_platform.cmake)       # CEF 根目录(平台相关)
include(cmake/memoc_platform_sources.cmake)  # 主程序平台源文件清单
include(cmake/memoc_storage.cmake)        # storage 三层静态库
include(cmake/memoc_agent.cmake)          # agent infra / product 两层
include(cmake/memoc_grep.cmake)           # 内容检索引擎(Rust → memoc_grep.dll)
include(cmake/memoc_apps.cmake)           # apps 入口(agent_cli / ag) + 资源部署
include(cmake/memoc_main.cmake)           # memoc 主程序 + 跨平台自测
