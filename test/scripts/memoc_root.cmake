# 仓库根定位：测试工程分散在 test/scripts/*/，深度会变，故按标记文件 agents.md 上溯，不写死 ../..。
set(MEMOC_ROOT "${CMAKE_CURRENT_LIST_DIR}")
foreach(_i RANGE 1 8)
    if(EXISTS "${MEMOC_ROOT}/agents.md")
        break()
    endif()
    get_filename_component(MEMOC_ROOT "${MEMOC_ROOT}/.." ABSOLUTE)
endforeach()
if(NOT EXISTS "${MEMOC_ROOT}/agents.md")
    message(FATAL_ERROR "找不到仓库根（缺少 agents.md）：从 ${CMAKE_CURRENT_LIST_DIR} 上溯 8 级未命中")
endif()

# ── OpenSSL 根目录：单一出口（所有测试工程共用） ─────────────────────────────
# 主工程（agent_support 的 HTTPS 依赖）与测试工程必须链**同一套** OpenSSL：
# import lib 与运行时 DLL 不是一份 ⇒ 运行期符号缺失。
# 根目录取自主工程 CMakeCache（那里记的才是实际构建用的那一份）；
# 主工程没记时再按标准安装位置探测（VCPKG_ROOT / D:\vcpkg / C:\vcpkg）。
# 🔴 一律 FORCE 覆盖：测试构建目录的旧缓存里常留着「已删除的安装路径」，
#    非 FORCE 的 set(CACHE) 不会改已有条目 ⇒ find_package(OpenSSL) 命中死路径 ⇒
#    configure 报 "Target ... links to: OpenSSL::SSL but the target was not found"。
set(_memoc_main_cache "${MEMOC_ROOT}/build/release/cmake/CMakeCache.txt")
if(EXISTS "${_memoc_main_cache}")
    file(STRINGS "${_memoc_main_cache}" _ossl_inc_line REGEX "^OPENSSL_INCLUDE_DIR:[A-Z]+=")
    file(STRINGS "${_memoc_main_cache}" _ossl_root_line REGEX "^OPENSSL_ROOT_DIR:[A-Z]+=")
    file(STRINGS "${_memoc_main_cache}" _ossl_ssl_line REGEX "^OPENSSL_SSL_LIBRARY:[A-Z]+=")
    file(STRINGS "${_memoc_main_cache}" _ossl_crypto_line REGEX "^OPENSSL_CRYPTO_LIBRARY:[A-Z]+=")
    string(REGEX REPLACE "^[^=]*=" "" _ossl_inc "${_ossl_inc_line}")
    string(REGEX REPLACE "^[^=]*=" "" _ossl_root "${_ossl_root_line}")
    string(REGEX REPLACE "^[^=]*=" "" _ossl_ssl "${_ossl_ssl_line}")
    string(REGEX REPLACE "^[^=]*=" "" _ossl_crypto "${_ossl_crypto_line}")
    if(NOT _ossl_root AND _ossl_inc)
        string(REGEX REPLACE "/include$" "" _ossl_root "${_ossl_inc}")
    endif()
    if(_ossl_root AND EXISTS "${_ossl_root}/include/openssl/ssl.h")
        set(OPENSSL_ROOT_DIR "${_ossl_root}" CACHE PATH "OpenSSL 根目录" FORCE)
    endif()
    if(_ossl_inc AND EXISTS "${_ossl_inc}/openssl/ssl.h")
        set(OPENSSL_INCLUDE_DIR "${_ossl_inc}" CACHE PATH "OpenSSL 头文件目录" FORCE)
    endif()
    if(_ossl_ssl AND EXISTS "${_ossl_ssl}")
        set(OPENSSL_SSL_LIBRARY "${_ossl_ssl}" CACHE FILEPATH "OpenSSL SSL 库" FORCE)
    endif()
    if(_ossl_crypto AND EXISTS "${_ossl_crypto}")
        set(OPENSSL_CRYPTO_LIBRARY "${_ossl_crypto}" CACHE FILEPATH "OpenSSL Crypto 库" FORCE)
    endif()
endif()
if(NOT OPENSSL_ROOT_DIR OR NOT EXISTS "${OPENSSL_ROOT_DIR}/include/openssl/ssl.h")
    foreach(_cand "$ENV{VCPKG_ROOT}/installed/x64-windows"
                  "D:/vcpkg/installed/x64-windows"
                  "C:/vcpkg/installed/x64-windows")
        if(EXISTS "${_cand}/include/openssl/ssl.h")
            set(OPENSSL_ROOT_DIR "${_cand}" CACHE PATH "OpenSSL 根目录" FORCE)
            break()
        endif()
    endforeach()
endif()

# 🔴 FindOpenSSL 的 MSVC 分支用的是 SSL_EAY_*/LIB_EAY_* 这组**旧缓存变量**，
#    并且会覆盖上面设好的 OPENSSL_SSL_LIBRARY / OPENSSL_CRYPTO_LIBRARY。
#    旧构建目录里若留着「已删除的安装路径」⇒ 找到的是死文件 ⇒ EXISTS 为假 ⇒
#    OpenSSL::SSL 目标压根不创建 ⇒ configure 报 "target was not found"。
#    ⇒ 指向不存在文件的旧变量一律清掉，让 FindOpenSSL 按 OPENSSL_ROOT_DIR 重找。
foreach(_memoc_eay SSL_EAY LIB_EAY SSL_EAY_RELEASE SSL_EAY_DEBUG
                    LIB_EAY_RELEASE LIB_EAY_DEBUG
                    SSL_EAY_LIBRARY_RELEASE SSL_EAY_LIBRARY_DEBUG
                    LIB_EAY_LIBRARY_RELEASE LIB_EAY_LIBRARY_DEBUG)
    if(DEFINED ${_memoc_eay} AND NOT EXISTS "${${_memoc_eay}}")
        unset(${_memoc_eay} CACHE)
    endif()
endforeach()
