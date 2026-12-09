# memoc_platform_sources.cmake —— 主程序(memoc)的平台源文件清单
# Windows 全量 GLOB；Linux/mac 用跨平台核心清单(避免扫进 Windows 专属源)。
# ---------- 源文件：公共核心 + 平台适配层（主程序 memoc 用）----------
# 注：src/apps/ 被下方 FILTER 排除，避免重复编译 apps 入口。
# memoc.cpp 走显式 add_executable(memoc ...) 收。
if(WIN32)
    file(GLOB_RECURSE SRC_CORE CONFIGURE_DEPENDS
         "${MEMC_SRC}/core/*.cpp"
         "${MEMC_SRC}/window/*.cpp"
         "${MEMC_SRC}/utils/*.cpp"
         "${MEMC_SRC}/*.cpp")
    list(FILTER SRC_CORE EXCLUDE REGEX "/src/utils/platform/")
    list(FILTER SRC_CORE EXCLUDE REGEX "/src/agent/")
    list(FILTER SRC_CORE EXCLUDE REGEX "/src/apps/")
    # third_party（ftxui 数百个 cpp，2026-10-19 起不再引入）与 utils/support
    # （http_client/settings 已编进 agent_support/memoc_util）都不能进主程序编译单元，
    # 否则前者重复编译、后者 LNK2005 重定义。
    list(FILTER SRC_CORE EXCLUDE REGEX "/third_party/")
    list(FILTER SRC_CORE EXCLUDE REGEX "/utils/support/")
    # src/utils/ws/ 归 memoc_ws 静态库（见 memoc_storage.cmake 模块⑤-a）。
    # 本 GLOB 会递归扫到 src/utils/*.cpp ⇒ 必须排除，否则同一 TU 既进主程序又进静态库 → LNK2005。
    list(FILTER SRC_CORE EXCLUDE REGEX "/utils/ws/")
    # src/storage/*.cpp 归 agent_storage（TUI 与 agent_cli 共用）。
    # 上面第 4 条 "${MEMC_SRC}/*.cpp" 是 GLOB_RECURSE，会递归扫到它们；
    # 不排除的两个后果：① 与 agent_storage 重复编译 LNK2005；
    # ② memoc 的链接表（下方 target_link_libraries）里没有 sqlite3，
    #    而 agent_storage 的符号会引用 sqlite3_open_v2 等 → 未解析外部符号。
    list(FILTER SRC_CORE EXCLUDE REGEX "/src/storage/")
    # src/utils/process_*.cpp（process_win / process_posix）归 memoc_proc 静态库（见 §1.1）。
    # agent_infra 的 builtin 工具（proc_run/proc_kill）要用 proc::Start，
    # 同一 TU 若同时进主程序与静态库 → LNK2005 重定义。
    list(FILTER SRC_CORE EXCLUDE REGEX "/src/utils/process_(win|posix)\\.cpp$")
    list(FILTER SRC_CORE EXCLUDE REGEX "/src/utils/procgroup_util\\.cpp$")
    # src/utils/platform/*.cpp 归 memoc_platform 静态库（memoc_storage.cmake ⑤-b）：
    # 上面 /src/utils/platform/ 的 FILTER 已把它挡在主程序 TU 之外，plat:: 符号由库里提供。
else()
    # 窗口层只收跨平台实现：webview_window_proc.cpp（WndProc）与 webview_d70_hook.cpp
    # 是 Windows 专属（Win32 消息循环 / D70 钩子），Linux 不编。
    set(SRC_CORE
        "${MEMC_APPS}/memoc.cpp"
        "${MEMC_SRC}/window/webview_window.cpp"
        "${MEMC_SRC}/window/webview_window_client.cpp"
        "${MEMC_SRC}/window/webview_cef.cpp"
        "${MEMC_SRC}/window/webview_diag.cpp"
        "${MEMC_SRC}/window/web_browser_host.cpp"
        "${MEMC_SRC}/window/web_browser_tabs.cpp"
        "${MEMC_SRC}/window/window_tray.cpp")
    # midware 与 utils/download 走 GLOB（与 Windows 分支同一口径）：这两层只经
    # `#ifdef _WIN32` 隔离平台差异，逐文件手抄清单一旦漏一个 ⇒ 链接期才暴露一大片
    # undefined reference（2026-11-05 实测漏了 project_bridge_* 与 registry_store 共 7 个）。
    # 例外：midware/chat/agent_chat.cpp 归 agent_product 静态库（见 memoc_storage.cmake）。
    file(GLOB_RECURSE SRC_MIDWARE CONFIGURE_DEPENDS "${MEMC_SRC}/midware/*.cpp")
    list(FILTER SRC_MIDWARE EXCLUDE REGEX "/midware/chat/agent_chat\\.cpp$")
    file(GLOB_RECURSE SRC_DOWNLOAD CONFIGURE_DEPENDS "${MEMC_SRC}/utils/download/*.cpp")
    list(APPEND SRC_CORE ${SRC_MIDWARE} ${SRC_DOWNLOAD})
    # platform_linux.cpp 归 memoc_platform 静态库（memoc_storage.cmake ⑤-b），由 memoc_proc
    # 传递链接；此处再编一份会与库里的 plat:: 符号重复定义。
endif()