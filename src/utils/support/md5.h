// utils/support/md5.h —— MD5 摘要（头文件内联，零依赖）：给缓存文件生成短串码。
// 用途：grep_search 结果超限落缓存后，用「请求参数」的 MD5 短码当缓存键，
// 模型凭这个短码 + offset/limit 用 grep_read 分页读回。
#pragma once

#include <cstdint>
#include <cstring>
#include <string>

namespace memoc::util {

namespace detail {

// MD5 每轮用的移位量表。
inline constexpr int kMd5Shift[64] = {
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

// MD5 的 K 常量：floor(2^32 × abs(sin(i+1)))，标准表。
inline constexpr uint32_t kMd5K[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au,
    0xa8304613u, 0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
    0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u,
    0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u,
    0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
    0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
    0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u,
    0xffeff47du, 0x85845dd1u, 0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
    0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u};

inline uint32_t rotl32(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }

// MD5 的一轮：F 函数按轮次分派 + 移位加法。
inline void md5Round(uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d,
                     const uint32_t* m, int i) {
    uint32_t f = 0;
    int g = 0;
    if (i < 16) {
        f = (*b & *c) | (~*b & *d);
        g = i;
    } else if (i < 32) {
        f = (*d & *b) | (~*d & *c);
        g = (5 * i + 1) % 16;
    } else if (i < 48) {
        f = *b ^ *c ^ *d;
        g = (3 * i + 5) % 16;
    } else {
        f = *c ^ (*b | ~*d);
        g = (7 * i) % 16;
    }
    const uint32_t tmp = *d;
    *d = *c;
    *c = *b;
    *b = *b + rotl32(*a + f + kMd5K[i] + m[g], kMd5Shift[i]);
    *a = tmp;
}

// 处理一个 64 字节分组，就地更新 h[4]。
inline void md5Block(uint32_t h[4], const unsigned char* block) {
    uint32_t m[16];
    for (int i = 0; i < 16; ++i) {
        const unsigned char* p = block + i * 4;
        m[i] = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
               ((uint32_t)p[3] << 24);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; ++i) md5Round(&a, &b, &c, &d, m, i);
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
}

}  // namespace detail

// 数据的 MD5 摘要（32 位小写十六进制）。
inline std::string md5Hex(const std::string& data) {
    uint32_t h[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    std::string msg = data;
    const uint64_t bitLen = (uint64_t)data.size() * 8ull;
    msg.push_back((char)0x80);
    while (msg.size() % 64 != 56) msg.push_back('\0');
    for (int i = 0; i < 8; ++i) msg.push_back((char)((bitLen >> (8 * i)) & 0xFF));
    for (std::size_t off = 0; off < msg.size(); off += 64) {
        detail::md5Block(h, (const unsigned char*)msg.data() + off);
    }

    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 4; ++i) {
        for (int k = 0; k < 4; ++k) {
            const unsigned char byte = (unsigned char)((h[i] >> (8 * k)) & 0xFF);
            out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0x0F]);
        }
    }
    return out;
}

// MD5 短串码（默认 8 位十六进制）：缓存文件的键。
inline std::string md5Short(const std::string& data, std::size_t len = 8) {
    const std::string full = md5Hex(data);
    return full.substr(0, len < full.size() ? len : full.size());
}

}  // namespace memoc::util
