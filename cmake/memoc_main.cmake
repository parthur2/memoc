# memoc_main.cmake —— memoc 主程序(target memoc → memoc.exe) + 跨平台自测
# 入口 = src/apps/memoc.cpp；CEF + GDI+ 链接；主开发方向。
# ============================================================
# 3. memoc 主程序（target memoc → memoc.exe）
#    入口 = src/apps/memoc.cpp（原 memc.cpp,2026-10-19 改名）；CEF + GDI+ 链接。
#    主开发方向:2026-10-19 后唯一保留的桌面二进制;其余 TU 都为它服务。
# ============================================================
add_executable(memoc WIN32 ${SRC_CORE} ${MEMC_APPS}/memoc.cpp)

# 统一编译口径：复用 agent_apply_flags（cxx20 + /utf-8 /EHsc /W3 + NOMINMAX/UNICODE/_UNICODE
# + SDK ucrt 前置 + shim + src/agent + src/utils include），与 agent_* 库、apps 入口完全同一套。
agent_apply_flags(memoc)

target_include_directories(memoc PRIVATE
    "${MEMC_SRC}"
    "${MEMC_APPS}"
    "${CEF_DIR}"
    "${CEF_DIR}/include")

if(WIN32)
    # CEF import lib 按配置选：CEF 包同时带 Debug\ 与 Release\。
    # libcef_dll_wrapper.lib：CEF 官方 CMake 的 CEF_RUNTIME_LIBRARY_FLAG(/MT) 会派生出
    #   Debug=/MTd、Release=/MT（见 cef_.../cmake/cef_variables.cmake:423）。用**多配置生成器**
    #   编一次即得两份（scripts/build.ps1 §3.6 负责），故此处按 $<CONFIG> 取。
    #   回退：未构建过时用旧的单配置 build_wrapper（/MT，Debug 链它会 LNK2038）。
    set(CEF_WRAPPER_LIB "${CEF_DIR}/build_wrapper_vs/libcef_dll_wrapper/$<CONFIG>/libcef_dll_wrapper.lib")
    if(NOT EXISTS "${CEF_DIR}/build_wrapper_vs/libcef_dll_wrapper/Release/libcef_dll_wrapper.lib")
        message(WARNING "未找到多配置 libcef_dll_wrapper（${CEF_DIR}/build_wrapper_vs）：回退旧单配置 build_wrapper；Debug 会 LNK2038，请先跑 scripts/build.ps1 -Config Debug")
        set(CEF_WRAPPER_LIB "${CEF_DIR}/build_wrapper/libcef_dll_wrapper/libcef_dll_wrapper.lib")
    endif()
    target_link_libraries(memoc PRIVATE
        agent_support memoc_util
        memoc_ws
        agent_product agent_infra storage_product_bridge
        "${CEF_WRAPPER_LIB}"
        "${CEF_DIR}/$<IF:$<CONFIG:Debug>,Debug,Release>/libcef.lib"
        user32 gdi32 shell32 comctl32 dwmapi gdiplus ole32 oleaut32 shlwapi advapi32 version)
    # 🔴 /MANIFEST:NO **不可移除**：本项目 exe 的清单由 app.rc:27 手工嵌入
    #   （`1 24 "app.manifest"`，1=资源ID, 24=RT_MANIFEST，内容 = asInvoker + comctl32 v6）；
    #   /MANIFEST:NO 的作用是**禁止 linker 再嵌一份**，删掉即两份撞车，
    #   链接失败于 CVTRES CVT1100「资源重复。类: MANIFEST, 名: 1」+ LINK LNK1123。
    target_link_options(memoc PRIVATE /MANIFEST:NO)
    if(EXISTS "${CMAKE_SOURCE_DIR}/app.rc")
        target_sources(memoc PRIVATE "${CMAKE_SOURCE_DIR}/app.rc")
    endif()
elseif(APPLE)
    target_compile_options(memoc PRIVATE -std=c++20 -fobjc-arc)
    target_link_libraries(memoc PRIVATE
        agent_support memoc_util
        memoc_ws
        agent_product agent_infra storage_product_bridge
        "${CEF_DIR}/build/libcef_dll_wrapper/libcef_dll_wrapper.a"
        "${CEF_DIR}/Release/libcef.dylib")
    target_link_options(memoc PRIVATE
        -Wl,-rpath,@executable_path/../Frameworks -Wl,-rpath,@loader_path
        -framework Cocoa -framework CoreFoundation -framework CoreServices
        -framework IOKit -framework Security -framework SystemConfiguration)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
    target_compile_options(memoc PRIVATE -std=c++20 -fPIC ${GTK3_CFLAGS_OTHER})
    target_include_directories(memoc PRIVATE ${GTK3_INCLUDE_DIRS})
    # 与 Windows 分支同一组自研静态库（缺了就只剩 CEF/GTK 能解，自研符号全悬空）；
    # sqlite3 由 agent_storage 传递带来。平台专属库只差 Windows 的 user32/gdi32 那批。
    target_link_libraries(memoc PRIVATE
        agent_support memoc_util
        memoc_ws
        agent_product agent_infra storage_product_bridge
        "${CEF_DIR}/build/libcef_dll_wrapper/libcef_dll_wrapper.a"
        "${CEF_DIR}/Release/libcef.so"
        ${GTK3_LIBRARIES} pthread dl X11)
    target_link_options(memoc PRIVATE -Wl,-rpath,\$ORIGIN)
endif()

agent_deploy_runtime_assets(memoc)
agent_deploy_grep_dll(memoc)

# ---------- 跨平台自测（CLI，无 CEF，两平台均可编译运行验证） ----------
# plat:: 实现不再随 target 源列表编（Windows 会与 memoc_platform 重复定义），统一链 ⑤-b 库。
add_executable(plat_selftest ${MEMC_SRC}/utils/platform/plat_selftest.cpp)
target_include_directories(plat_selftest PRIVATE "${MEMC_SRC}")
target_link_libraries(plat_selftest PRIVATE memoc_platform)
if(WIN32)
    target_compile_definitions(plat_selftest PRIVATE NOMINMAX UNICODE _UNICODE)
    target_compile_options(plat_selftest PRIVATE /utf-8 /EHsc)
    target_link_libraries(plat_selftest PRIVATE advapi32)
endif()

# ---------- builtin 工具清单自测（打印「工具名 + 有无执行器」）----------
# 用途：闸门要核对「注册表里的工具」与「agent yaml 白名单」是否一致，
# 不靠读源码猜（源码级断言会随重构腐坏），而是问**编译产物**要真名单。
add_executable(tool_list_selftest ${MEMC_AGENT}/infra/tool/toolsmanager/tool_list_selftest.cpp)
agent_apply_flags(tool_list_selftest)
target_link_libraries(tool_list_selftest PRIVATE agent_infra memoc_util)

# ---------- sidecar 通道自测（宿主起 sidecar 的一问一答是否顺序对应）----------
# 用途：宿主把 sidecar 的 stderr 并进 stdout 会让每个工具调用拿到**上一个请求**的响应，
# 而直起 sidecar 的闸门绕过了宿主 ⇒ 只有这个 target 能覆盖宿主那条通道。

# ---------- 技能索引并发自测（多线程同时取清单 / 查条目 / 重建索引）----------
# 用途：{skills_block} 在每轮每条 Agent 线程上都要取一次清单，子 Agent 各自起线程 ⇒
# 多线程同时进 SkillStore 是常态。这个 target 就是那次写访问冲突（memoc.exe+0x22B82C）的回归测试。
add_executable(skill_store_concurrency_test
               ${CMAKE_SOURCE_DIR}/test/scripts/skill_store_concurrency_test.cpp)
agent_apply_flags(skill_store_concurrency_test)
target_link_libraries(skill_store_concurrency_test PRIVATE agent_infra memoc_util)

# ---------- SEH 崩溃落盘自测（未处理的结构化异常必须留下异常码与命中地址）----------
# 用途：主程序只挂 set_terminate 时，访问冲突/堆破坏这类 SEH 异常不写盘 ⇒ 崩了没痕迹。
# 这个 target 直接调 src/utils/crash_seh.h 里的同一个过滤器，核对写出来的内容。
add_executable(crash_seh_selftest ${CMAKE_SOURCE_DIR}/test/scripts/crash_seh_selftest.cpp)
agent_apply_flags(crash_seh_selftest)

# ---------- 上传附件自测（<filelist> 标签解析 / 文本内联 / 图片 base64 / 10MB 上限）----------
# 用途：附件内容由后端读（前端内联二进制会变成乱码），这条链是「上传的附件真的送进模型」的唯一保证。
add_executable(upload_selftest ${CMAKE_SOURCE_DIR}/test/scripts/upload_selftest.cpp)
agent_apply_flags(upload_selftest)
target_sources(upload_selftest PRIVATE
    ${MEMC_SRC}/midware/upload/upload_files.cpp
    ${MEMC_SRC}/midware/upload/file_list_tags.cpp
    ${MEMC_SRC}/midware/upload/file_payload.cpp
    ${MEMC_SRC}/midware/upload/img_codec.cpp)
target_include_directories(upload_selftest PRIVATE ${MEMC_SRC})
target_link_libraries(upload_selftest PRIVATE memoc_util gdiplus)

# ---------- toast_log persist selftest (registry.db.toast_log write/read path) ----------
# Purpose: prove the notice/notice-log really lands in registry.db (table exists, fields intact,
#          category filter, limit, trim, and a legacy DB auto-creates the missing table).
add_executable(toast_log_persist_test ${CMAKE_SOURCE_DIR}/test/scripts/storage/test_toast_log.cpp)
agent_apply_flags(toast_log_persist_test)
target_link_libraries(toast_log_persist_test PRIVATE storage_product_bridge memoc_util)

# ============================================================
# 4. 运行时资源拷贝（src/.memoc/ 下的 agent/*.yaml 由 scripts/build.ps1 §5.0 整体覆盖；
#    config.yaml / settings.json 均已退役，v1.14.0 起不再参与拷贝）
# ============================================================
