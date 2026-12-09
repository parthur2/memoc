// utils/support/os_util.cpp —— 运行平台识别实现（编译期宏判定，零依赖）。
#include "support/os_util.h"

namespace memoc::util {

std::string currentOsName() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#elif defined(__linux__)
    return "Linux";
#else
    return "Unknown";
#endif
}

}  // namespace memoc::util
