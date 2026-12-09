// ws_frame.cpp —— RFC 6455 帧编解码实现
#include "ws_frame.h"

#include <random>

namespace midware {
namespace ws {
namespace {

// 帧头解析的中间结果
struct HeaderInfo {
    bool fin = false;
    Opcode op = Opcode::Text;
    bool masked = false;
    uint64_t len = 0;
    uint32_t maskKey = 0;
    size_t headerLen = 0;
};

// 控制帧（close/ping/pong）判定
bool isControl(Opcode op) {
    return op == Opcode::Close || op == Opcode::Ping || op == Opcode::Pong;
}

void appendBe16(std::string& out, uint16_t v) {
    out.push_back((char)(uint8_t)(v >> 8));
    out.push_back((char)(uint8_t)v);
}

void appendBe32(std::string& out, uint32_t v) {
    for (int i = 3; i >= 0; --i) out.push_back((char)(uint8_t)(v >> (8 * i)));
}

void appendBe64(std::string& out, uint64_t v) {
    for (int i = 7; i >= 0; --i) out.push_back((char)(uint8_t)(v >> (8 * i)));
}

uint16_t readBe16(const char* p) {
    return (uint16_t)(((uint8_t)p[0] << 8) | (uint8_t)p[1]);
}

uint32_t readBe32(const char* p) {
    return ((uint32_t)(uint8_t)p[0] << 24) | ((uint32_t)(uint8_t)p[1] << 16) |
           ((uint32_t)(uint8_t)p[2] << 8) | (uint32_t)(uint8_t)p[3];
}

uint64_t readBe64(const char* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | (uint8_t)p[i];
    return v;
}

// 随机掩码键（0 会被 encodeMaskedFrame 当成「请随机」，故这里保证非 0）
uint32_t randomMaskKey() {
    std::random_device rd;
    uint32_t k = ((uint32_t)rd() << 16) ^ (uint32_t)rd();
    return k ? k : 0x9E3779B9u;
}

// 组帧：写头（+掩码位/掩码键）+ 载荷；maskKey 非空指针 ⇒ 带掩码
std::string buildFrame(Opcode op, const std::string& payload, bool fin, const uint32_t* maskKey) {
    std::string out;
    out.reserve(payload.size() + 14);
    out.push_back((char)(uint8_t)((fin ? 0x80u : 0u) | (uint8_t)op));
    const bool masked = maskKey != nullptr;
    const uint8_t maskBit = masked ? 0x80u : 0x00u;
    const uint64_t len = (uint64_t)payload.size();
    if (len < 126) {
        out.push_back((char)(uint8_t)(len | maskBit));
    } else if (len <= 0xFFFF) {
        out.push_back((char)(uint8_t)(126u | maskBit));
        appendBe16(out, (uint16_t)len);
    } else {
        out.push_back((char)(uint8_t)(127u | maskBit));
        appendBe64(out, len);
    }
    if (!masked) {
        out += payload;
        return out;
    }
    appendBe32(out, *maskKey);
    std::string body = payload;
    applyMask(body, *maskKey);
    out += body;
    return out;
}

// 解析载荷长度（7 位 / 126+2 字节 / 127+8 字节）
// 返回 false 时 err 空 = 数据不够，err 非空 = 协议错误
bool parsePayloadLen(const char* d, size_t n, uint8_t len7, uint64_t& len, size_t& extLen,
                      std::string& err) {
    if (len7 == 126) {
        if (n < 4) return false;
        len = readBe16(d + 2);
        extLen = 2;
        return true;
    }
    if (len7 == 127) {
        if (n < 10) return false;
        len = readBe64(d + 2);
        if (len >> 63) {
            err = "64-bit length MSB must be zero";
            return false;
        }
        extLen = 8;
        return true;
    }
    len = len7;
    extLen = 0;
    return true;
}

// 解析帧头；返回 false 时 err 空 = 数据不够，err 非空 = 协议错误
bool parseHeader(const char* d, size_t n, HeaderInfo& h, std::string& err) {
    if (n < 2) return false;
    const uint8_t b0 = (uint8_t)d[0];
    const uint8_t b1 = (uint8_t)d[1];
    if (b0 & 0x70u) {
        err = "RSV bits must be zero (no extension negotiated)";
        return false;
    }
    if (!opcodeFromByte(b0 & 0x0Fu, h.op)) {
        err = "unknown opcode";
        return false;
    }
    h.fin = (b0 & 0x80u) != 0;
    h.masked = (b1 & 0x80u) != 0;
    if (!h.masked) {
        err = "client frame must be masked";
        return false;
    }
    size_t extLen = 0;
    if (!parsePayloadLen(d, n, b1 & 0x7Fu, h.len, extLen, err)) return false;
    if (isControl(h.op)) {
        if (h.len > 125) {
            err = "control frame payload exceeds 125 bytes";
            return false;
        }
        if (!h.fin) {
            err = "control frame must not be fragmented";
            return false;
        }
    }
    h.headerLen = 2 + extLen + 4;
    if (n < h.headerLen) return false;
    h.maskKey = readBe32(d + h.headerLen - 4);
    return true;
}

}  // namespace

bool opcodeFromByte(uint8_t v, Opcode& out) {
    switch (v) {
        case 0x0: out = Opcode::Continuation; return true;
        case 0x1: out = Opcode::Text; return true;
        case 0x2: out = Opcode::Binary; return true;
        case 0x8: out = Opcode::Close; return true;
        case 0x9: out = Opcode::Ping; return true;
        case 0xA: out = Opcode::Pong; return true;
        default: return false;
    }
}

const char* opcodeName(Opcode op) {
    switch (op) {
        case Opcode::Continuation: return "continuation";
        case Opcode::Text: return "text";
        case Opcode::Binary: return "binary";
        case Opcode::Close: return "close";
        case Opcode::Ping: return "ping";
        case Opcode::Pong: return "pong";
    }
    return "unknown";
}

void applyMask(std::string& data, uint32_t key) {
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = (char)((uint8_t)data[i] ^ (uint8_t)((key >> (8 * (3 - (i % 4)))) & 0xFFu));
    }
}

std::string encodeFrame(Opcode op, const std::string& payload, bool fin) {
    return buildFrame(op, payload, fin, nullptr);
}

std::string encodeMaskedFrame(Opcode op, const std::string& payload, bool fin, uint32_t maskKey) {
    const uint32_t key = maskKey ? maskKey : randomMaskKey();
    return buildFrame(op, payload, fin, &key);
}

bool parseFrame(const char* data, size_t n, Frame& out, size_t& consumed, std::string& err) {
    consumed = 0;
    err.clear();
    HeaderInfo h;
    if (!parseHeader(data, n, h, err)) return false;
    const uint64_t total = (uint64_t)h.headerLen + h.len;
    if ((uint64_t)n < total) return false;
    out.fin = h.fin;
    out.op = h.op;
    out.len = h.len;
    out.payload.assign(data + h.headerLen, (size_t)h.len);
    if (h.masked) applyMask(out.payload, h.maskKey);
    consumed = (size_t)total;
    return true;
}

}  // namespace ws
}  // namespace midware
