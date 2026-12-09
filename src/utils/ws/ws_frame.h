// ws_frame.h —— RFC 6455 帧编解码（WS 传输层基础件）
// 方向约定：parseFrame 按「客户端 → 服务端」口径解析（客户端帧必须带掩码位）；
//           服务端发出的帧用 encodeFrame（不掩码）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace midware {
namespace ws {

// RFC 6455 §5.2 操作码
enum class Opcode : uint8_t {
    Continuation = 0x0,
    Text        = 0x1,
    Binary      = 0x2,
    Close       = 0x8,
    Ping        = 0x9,
    Pong        = 0xA,
};

// 字节值 → 操作码；非法操作码返回 false
bool opcodeFromByte(uint8_t v, Opcode& out);

// 操作码 → 英文名（诊断/日志用）
const char* opcodeName(Opcode op);

// 一帧的结构（payload 已是掩码还原后的明文）
struct Frame {
    bool fin = true;
    Opcode op = Opcode::Text;
    uint64_t len = 0;
    std::string payload;
};

// 服务端 → 客户端：编一帧（不带掩码位）
// op: 操作码；payload: 载荷明文；fin: 是否为最后一帧（分片用）
std::string encodeFrame(Opcode op, const std::string& payload, bool fin = true);

// 客户端 → 服务端：编一帧（必须带掩码位）
// maskKey: 0 ⇒ 随机生成掩码键；非 0 ⇒ 用给定键（测试/回放用）
std::string encodeMaskedFrame(Opcode op, const std::string& payload, bool fin = true,
                              uint32_t maskKey = 0);

// 掩码：data[i] ^= 掩码键的第 (3 - i%4) 字节（RFC 6455 §5.3 的轮转异或）
// key: 32 位掩码键；data: 就地改写
void applyMask(std::string& data, uint32_t key);

// 解析一帧（客户端 → 服务端口径：必须带掩码位）
// data/n: 输入缓冲；out: 解析结果；consumed: 成功时=本帧字节数，失败时=0；
// err: 失败原因（空串 = 只是「数据还不够」，不是协议错误）
// 返回 true 表示解析出完整一帧
bool parseFrame(const char* data, size_t n, Frame& out, size_t& consumed, std::string& err);

}  // namespace ws
}  // namespace midware
