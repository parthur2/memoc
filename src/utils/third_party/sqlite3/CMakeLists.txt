# ============================================================
# vendored SQLite amalgamation（与 ftxui 同构：由根 CMakeLists.txt add_subdirectory 引入）
#   仅含官方 amalgamation 的 sqlite3.c + sqlite3.h；不作 project()，不改全局变量。
#   运行库口径必须与全仓一致（根 CMakeLists.txt:29 设 /MT），否则 MSVC LNK2038。
#
# 🔴 前置条件（根 CMakeLists.txt 必须满足，本文件无法自举）：
#   sqlite3.c 是 C 源文件，要求工程在**根** CMakeLists.txt 启用 C 语言，
#   即 `project(memoc LANGUAGES CXX C)` 或根级 `enable_language(C)`。
#   实测 CMake 4.4.0：在子目录调用 enable_language(C) 无效，会在 generate 期报
#   "The language C was requested for compilation but was not enabled. To enable a
#    language it needs to be specified in a 'project' or 'enable_language' command
#    in the root CMakeLists.txt"。故 C 的启用必须由根工程负责。
# ============================================================

# sqlite3.c 是 C 源文件，显式钉为 C 语言，避免被当成 C++ 编译。
set_source_files_properties(sqlite3.c PROPERTIES LANGUAGE C)

add_library(sqlite3 STATIC sqlite3.c)
target_include_directories(sqlite3 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

target_compile_definitions(sqlite3 PRIVATE
    SQLITE_ENABLE_JSON1
    SQLITE_THREADSAFE=1
    SQLITE_DEFAULT_WAL_SYNCHRONOUS=1
    SQLITE_OMIT_DEPRECATED)

set_target_properties(sqlite3 PROPERTIES POSITION_INDEPENDENT_CODE ON)

# 🔴 运行库一致性：与全仓 /MT 对齐（根 CMakeLists.txt:29 的全局口径为
#   "MultiThreaded$<$<CONFIG:Debug>:Debug>"）。显式设置以免继承出现偏差。
if(MSVC)
    set_property(TARGET sqlite3 PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
