// utils/support/shortid.h —— 短唯一 id（头文件内联，零依赖）：给「一次调用」打唯一标签。
// 用途：工具调用的去重标签（实时事件与落库用**同一个**标签 ⇒ 前端按标签去重）。
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

namespace memoc::util {

namespace detail {

// 进程级自增序号：同一次运行内绝不重复。
inline std::atomic<uint64_t>& shortIdCounter() {
    static std::atomic<uint64_t> c{0};
    return c;
}

// 进程级盐（启动时定一次）：跨进程 / 跨重启不撞。
inline uint64_t shortIdSalt() {
    static const uint64_t salt = []() -> uint64_t {
        const uint64_t now = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        return now * 0x9e3779b97f4a7c15ULL + 0x5bf03635ULL;
    }();
    return salt;
}

}  // namespace detail

// 生成 12 位十六进制的短 id（48 bit）：进程内唯一、跨进程几乎不可能撞。
inline std::string shortUuid() {
    static const char* kHex = "0123456789abcdef";
    const uint64_t n = detail::shortIdCounter().fetch_add(1) + 1;
    const uint64_t v = detail::shortIdSalt() ^ (n * 0x9e3779b97f4a7c15ULL);
    char buf[13];
    buf[12] = '\0';
    for (int i = 0; i < 12; ++i) buf[11 - i] = kHex[(v >> (i * 4)) & 0xF];
    return std::string(buf, 12);
}

}  // namespace memoc::util
