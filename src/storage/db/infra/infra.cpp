// storage/db/infra/infra.cpp —— 基础设施公共实现
#include "storage/db/infra/infra.h"

#include <chrono>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace agent::storage::db::infra {

std::string errOf(sqlite3* db, const char* what) {
    std::string s = what ? what : "sqlite";
    s += ": ";
    s += db ? sqlite3_errmsg(db) : "no connection";
    return s;
}

long long nowMs() {
#if defined(_WIN32)
    FILETIME ft;
    ::GetSystemTimeAsFileTime(&ft);
    unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (long long)(t / 10000ULL) - 11644473600000LL;
#else
    return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
#endif
}

}  // namespace agent::storage::db::infra