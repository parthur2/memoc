// ws_frame_test —— WS 传输层「帧编解码 + 握手 + 信封」的独立验证（2026-10-24）。
// 覆盖：帧往返（0/125/126/127/65535/65536 边界）/ 掩码（含 RFC §5.7 例子）/ 客户端未掩码被拒 /
//       控制帧 >125 被拒 / 数据不足=「需要更多数据」/ ping-pong-close / 握手 accept key + Origin / 信封组帧。
#include "ws_frame.h"
#include "ws_handshake.h"
#include "ws_protocol.h"
// Origin 白名单口径与 WS/SSE 共用一份，在 http_origin.h（🔴 f2715c1 从 ws_protocol.h 搬过来的）。
#include "http_origin.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(const char* name, bool cond, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
        std::printf("  PASS  %s\n", name);
    } else {
        ++g_fail;
        std::printf("  FAIL  %s%s%s\n", name, detail.empty() ? "" : " - ", detail.c_str());
    }
}

std::string makePayload(size_t n) {
    std::string s(n, 'a');
    for (size_t i = 0; i < n; ++i) s[i] = (char)('a' + (char)(i % 26));
    return s;
}

void testRoundTrip() {
    const size_t sizes[] = {0, 1, 125, 126, 127, 65535, 65536, 70000};
    for (size_t n : sizes) {
        const std::string payload = makePayload(n);
        const std::string wire =
            midware::ws::encodeMaskedFrame(midware::ws::Opcode::Text, payload, true, 0x11223344u);
        midware::ws::Frame f;
        size_t consumed = 0;
        std::string err;
        const bool ok = midware::ws::parseFrame(wire.data(), wire.size(), f, consumed, err);
        char name[96];
        std::snprintf(name, sizeof(name), "帧往返/长度 %zu 解出且载荷一致", n);
        check(name, ok && consumed == wire.size() && f.payload == payload && f.len == n &&
                        f.fin && f.op == midware::ws::Opcode::Text,
              err);
    }
}

void testServerHeader() {
    using midware::ws::Opcode;
    std::string w = midware::ws::encodeFrame(Opcode::Text, "", true);
    check("服务端帧/空载荷 ⇒ 2 字节头且无掩码位",
          w.size() == 2 && (uint8_t)w[0] == 0x81 && (uint8_t)w[1] == 0x00);
    w = midware::ws::encodeFrame(Opcode::Binary, makePayload(125), true);
    check("服务端帧/125 载荷 ⇒ 7 位长度",
          w.size() == 2 + 125 && (uint8_t)w[1] == 125 && (uint8_t)w[0] == 0x82);
    w = midware::ws::encodeFrame(Opcode::Text, makePayload(126), true);
    check("服务端帧/126 载荷 ⇒ 126 + 2 字节大端扩展长度",
          w.size() == 2 + 2 + 126 && (uint8_t)w[1] == 126 && (uint8_t)w[2] == 0 &&
              (uint8_t)w[3] == 126);
    w = midware::ws::encodeFrame(Opcode::Text, makePayload(65535), true);
    check("服务端帧/65535 载荷 ⇒ 126 + 2 字节大端扩展长度",
          w.size() == 2 + 2 + 65535 && (uint8_t)w[1] == 126);
    w = midware::ws::encodeFrame(Opcode::Text, makePayload(65536), true);
    check("服务端帧/65536 载荷 ⇒ 127 + 8 字节大端扩展长度",
          w.size() == 2 + 8 + 65536 && (uint8_t)w[1] == 127);
    w = midware::ws::encodeFrame(Opcode::Text, "x", false);
    check("服务端帧/fin=false ⇒ 首字节不带 FIN 位", (uint8_t)w[0] == 0x01);
}

void testMask() {
    std::string hello = "Hello";
    midware::ws::applyMask(hello, 0x37fa213du);
    const unsigned char expect[5] = {0x7f, 0x9f, 0x4d, 0x51, 0x58};
    bool ok = hello.size() == 5;
    for (size_t i = 0; i < hello.size() && i < 5; ++i) {
        ok = ok && ((unsigned char)hello[i] == expect[i]);
    }
    check("掩码/RFC 6455 §5.7：\"Hello\" + 键 0x37fa213d ⇒ 0x7f9f4d5158", ok);

    std::string s = makePayload(1000);
    const std::string orig = s;
    midware::ws::applyMask(s, 0xdeadbeefu);
    const bool changed = (s != orig);
    midware::ws::applyMask(s, 0xdeadbeefu);
    check("掩码/异或两次还原原文", changed && s == orig);
}

void testUnmaskedRejected() {
    const std::string w = midware::ws::encodeFrame(midware::ws::Opcode::Text, "hi", true);
    midware::ws::Frame f;
    size_t consumed = 99;
    std::string err;
    const bool ok = midware::ws::parseFrame(w.data(), w.size(), f, consumed, err);
    check("掩码位/客户端未掩码的帧被拒（协议错误）", !ok && !err.empty() && consumed == 0);
}

void testControlTooLong() {
    const std::string w =
        midware::ws::encodeMaskedFrame(midware::ws::Opcode::Ping, makePayload(126), true, 0x01020304u);
    midware::ws::Frame f;
    size_t consumed = 99;
    std::string err;
    const bool ok = midware::ws::parseFrame(w.data(), w.size(), f, consumed, err);
    check("控制帧/ping 载荷 126 字节被拒（上限 125）", !ok && !err.empty() && consumed == 0);
}

void testNeedMoreData() {
    const std::string w =
        midware::ws::encodeMaskedFrame(midware::ws::Opcode::Text, "hello world", true, 0x11223344u);
    const size_t cuts[] = {0, 1, 2, 5, 8, 16};
    for (size_t n : cuts) {
        midware::ws::Frame f;
        size_t consumed = 123;
        std::string err;
        const bool ok = midware::ws::parseFrame(w.data(), n, f, consumed, err);
        char name[96];
        std::snprintf(name, sizeof(name), "数据不足/只有 %zu 字节 ⇒ 「需要更多数据」而不是错误", n);
        check(name, !ok && err.empty() && consumed == 0);
    }

    const std::string big =
        midware::ws::encodeMaskedFrame(midware::ws::Opcode::Text, makePayload(300), true, 0x01020304u);
    midware::ws::Frame f;
    size_t consumed = 123;
    std::string err;
    const bool ok = midware::ws::parseFrame(big.data(), 5, f, consumed, err);
    check("数据不足/扩展长度只到一半 ⇒ 「需要更多数据」而不是错误",
          !ok && err.empty() && consumed == 0);
}

void testControlOpcodes() {
    using midware::ws::Opcode;
    const Opcode ops[] = {Opcode::Ping, Opcode::Pong, Opcode::Close};
    const char* names[] = {"ping", "pong", "close"};
    for (int k = 0; k < 3; ++k) {
        const std::string w = midware::ws::encodeMaskedFrame(ops[k], "x", true, 0x0a0b0c0du);
        midware::ws::Frame f;
        size_t consumed = 0;
        std::string err;
        const bool ok = midware::ws::parseFrame(w.data(), w.size(), f, consumed, err);
        char name[96];
        std::snprintf(name, sizeof(name), "控制帧/%s 操作码解析正确", names[k]);
        check(name, ok && f.op == ops[k] && f.payload == "x" && f.fin, err);
    }

    const std::string closeBody("\x03\xe8", 2);
    const std::string w = midware::ws::encodeMaskedFrame(Opcode::Close, closeBody, true, 0x0a0b0c0du);
    midware::ws::Frame f;
    size_t consumed = 0;
    std::string err;
    const bool ok = midware::ws::parseFrame(w.data(), w.size(), f, consumed, err);
    check("控制帧/close 带 2 字节状态码原样解出", ok && f.payload == closeBody, err);
}

void testProtocolErrors() {
    midware::ws::Frame f;
    size_t consumed = 0;
    std::string err;

    const std::string badOpcode("\x83\x80\x00\x00\x00\x00", 6);
    check("协议错误/未知操作码 0x3 被拒",
          !midware::ws::parseFrame(badOpcode.data(), badOpcode.size(), f, consumed, err) &&
              !err.empty());

    const std::string rsv("\xC1\x80\x00\x00\x00\x00", 6);
    err.clear();
    check("协议错误/RSV 位非 0 被拒",
          !midware::ws::parseFrame(rsv.data(), rsv.size(), f, consumed, err) && !err.empty());

    const std::string fragPing =
        midware::ws::encodeMaskedFrame(midware::ws::Opcode::Ping, "x", false, 0x0a0b0c0du);
    err.clear();
    check("协议错误/控制帧被分片（fin=false）被拒",
          !midware::ws::parseFrame(fragPing.data(), fragPing.size(), f, consumed, err) &&
              !err.empty());

    const std::string msb("\x82\xFF\x80\x00\x00\x00\x00\x00\x00\x00", 10);
    err.clear();
    check("协议错误/64 位长度最高位为 1 被拒",
          !midware::ws::parseFrame(msb.data(), msb.size(), f, consumed, err) && !err.empty());
}

void testHandshake() {
    check("握手/accept key 命中 RFC 6455 §1.3 官方示例",
          midware::ws::computeAcceptKey("dGhlIHNhbXBsZSBub25jZQ==") ==
              "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    check("握手/空 key 不崩", !midware::ws::computeAcceptKey("").empty());

    const std::string req =
        "GET /ws?sid=abc HTTP/1.1\r\n"
        "Host: 127.0.0.1:51234\r\n"
        "Upgrade: WebSocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "Origin: http://127.0.0.1:51234\r\n"
        "\r\n";
    check("握手/Upgrade: websocket 大小写不敏感判定为真", midware::ws::isWebSocketUpgrade(req));
    check("握手/非升级请求判定为假",
          !midware::ws::isWebSocketUpgrade("GET /events HTTP/1.1\r\nHost: x\r\n\r\n"));

    midware::ws::HandshakeRequest hr;
    std::string err;
    const bool ok = midware::ws::parseHandshakeRequest(req, hr, err);
    check("握手/请求行 + 头解析（method/path/query/key/version/origin）",
          ok && hr.method == "GET" && hr.path == "/ws" && hr.query == "sid=abc" &&
              hr.secWebSocketKey == "dGhlIHNhbXBsZSBub25jZQ==" && hr.secWebSocketVersion == "13" &&
              hr.origin == "http://127.0.0.1:51234",
          err);

    const std::string noKey =
        "GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n\r\n";
    err.clear();
    check("握手/缺 Sec-WebSocket-Key 被拒",
          !midware::ws::parseHandshakeRequest(noKey, hr, err) && !err.empty());

    const std::string resp = midware::ws::buildHandshakeResponse("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    check("握手/101 响应含状态行 + Sec-WebSocket-Accept + 结尾空行",
          resp.compare(0, 12, "HTTP/1.1 101") == 0 &&
              resp.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos &&
              resp.find("Upgrade: websocket") != std::string::npos &&
              resp.compare(resp.size() - 4, 4, "\r\n\r\n") == 0);
}

void testOrigin() {
    const int port = 51234;
    check("Origin/缺失放行", midware::originAllowed("", port));
    check("Origin/null 放行", midware::originAllowed("null", port));
    check("Origin/NULL 大小写不敏感放行", midware::originAllowed("NULL", port));
    check("Origin/file:// 放行（桌面端 UI 从 file:// 载入）", midware::originAllowed("file://", port));
    check("Origin/自己端口 127.0.0.1 放行", midware::originAllowed("http://127.0.0.1:51234", port));
    check("Origin/自己端口 localhost 放行", midware::originAllowed("http://localhost:51234", port));
    check("Origin/别的端口被拒", !midware::originAllowed("http://127.0.0.1:51235", port));
    check("Origin/外站被拒", !midware::originAllowed("http://evil.com", port));
    check("Origin/https 同端口被拒", !midware::originAllowed("https://127.0.0.1:51234", port));
}

void testEnvelopes() {
    using namespace midware::ws;
    check("信封/makeEvent 口径：t+sid+seq+ev 原样透传",
          makeEvent("s1", 7, "{\"t\":\"content\",\"text\":\"hi\"}") ==
              "{\"t\":\"ev\",\"sid\":\"s1\",\"seq\":7,\"ev\":{\"t\":\"content\",\"text\":\"hi\"}}");
    check("信封/makeGap 口径：t+sid+from+to",
          makeGap("s1", 3, 9) == "{\"t\":\"gap\",\"sid\":\"s1\",\"from\":3,\"to\":9}");
    check("信封/makeSubscribe 口径", makeSubscribe("s1") == "{\"t\":\"sub\",\"sid\":\"s1\"}");
    check("信封/makeUnsubscribe 口径", makeUnsubscribe("s1") == "{\"t\":\"unsub\",\"sid\":\"s1\"}");
    check("信封/makeResume 口径：t+sid+since",
          makeResume("s1", 42) == "{\"t\":\"resume\",\"sid\":\"s1\",\"since\":42}");
    check("信封/makePing 口径", makePing() == "{\"t\":\"ping\"}");
    check("信封/makePong 口径", makePong() == "{\"t\":\"pong\"}");
    check("信封/makeBye 口径", makeBye() == "{\"t\":\"bye\"}");
    check("信封/envelopeType 取顶层 t",
          envelopeType(makeEvent("s1", 1, "{\"t\":\"content\"}")) == "ev");
    check("信封/envelopeType 不被内层 t 干扰",
          envelopeType("{\"sid\":\"s\",\"ev\":{\"t\":\"content\"}}").empty());
    check("信封/envelopeType 非对象返回空串", envelopeType("not json").empty());
    check("信封/sid 里的引号被转义", makeSubscribe("a\"b") == "{\"t\":\"sub\",\"sid\":\"a\\\"b\"}");
}

}  // namespace

int main() {
    std::printf("[ws_frame] 帧编解码\n");
    testRoundTrip();
    testServerHeader();
    testMask();
    testUnmaskedRejected();
    testControlTooLong();
    testNeedMoreData();
    testControlOpcodes();
    testProtocolErrors();
    std::printf("[ws_frame] 握手\n");
    testHandshake();
    testOrigin();
    std::printf("[ws_frame] 信封\n");
    testEnvelopes();
    std::printf("%s %d passed, %d failed\n", g_fail ? "FAILED" : "OK", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
