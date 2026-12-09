# memoc_platform.cmake —— CEF 根目录(平台相关) + 平台差异说明
# 三平台共享同一套源码，平台分支用条件编译区分：
#   Windows: Job Object + 命名管道 + Win32 窗口 + GDI+ + powershell
#   Linux:   进程组(setsid) + Unix socket + X11 + bash
#   macOS:   进程组 + Unix socket + Cocoa + bash
# CEF 目录：默认从环境变量读取（Windows: CEF_DIR_WIN / macOS: CEF_DIR_MAC /
#   Linux: CEF_DIR_LINUX；Windows 未设置时有内置默认路径），也可在 CMake 缓存里
#   用 -DCEF_DIR_WIN=... 指定。
# ---------- CEF 根目录（平台相关） ----------
if(WIN32)
    set(CEF_DIR "$ENV{CEF_DIR_WIN}" CACHE PATH "CEF Windows 根目录")
    if(NOT CEF_DIR)
        set(CEF_DIR "${CMAKE_SOURCE_DIR}/cef_154.0.8037.58_windows64" CACHE PATH "" FORCE)
    endif()
elseif(APPLE)
    set(CEF_DIR "$ENV{CEF_DIR_MAC}" CACHE PATH "CEF macOS 根目录")
else()
    set(CEF_DIR "$ENV{CEF_DIR_LINUX}" CACHE PATH "CEF Linux 根目录")
endif()
if(NOT CEF_DIR)
    message(FATAL_ERROR "CEF 目录未设置：请设置环境变量 CEF_DIR_WIN / CEF_DIR_MAC / CEF_DIR_LINUX，或用 -DCEF_DIR_XXX=... 指定")
endif()
message(STATUS "CEF_DIR = ${CEF_DIR}")
