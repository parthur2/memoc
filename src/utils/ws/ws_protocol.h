// ws_protocol.h —— WS 传输层信封协议（纯头，header-only）
// 口径：uipc 事件 JSON 原样透传（不改 src/uipc/ 的事件词汇表），本层只加信封外壳。
// 落位 src/utils/ws/（2026-10-25 从 src/midware/http/ws/ 抽出）：WS 协议独立模块，零业务依赖。
#pragma once

#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// 流快照类型（hello 帧用）：ws_stream.h 不依赖本文件 ⇒ 无循环包含。
#include "ws_stream.h"

namespace midware {
namespace ws {

// 信封类型常量（信封里的 "t" 字段值）
constexpr const char* kEnvEvent = "ev";         // 一条 uipc 事件
constexpr const char* kEnvGap = "gap";           // 有缺口（sid / from / to）
constexpr const char* kEnvSubscribe = "sub";     // 订阅 sid
constexpr const char* kEnvUnsubscribe = "unsub"; // 取消订阅
constexpr const char* kEnvResume = "resume";     // 从某 seq 续传（sid / since）
constexpr const char* kEnvPing = "ping";
constexpr const char* kEnvPong = "pong";
constexpr const char* kEnvBye = "bye";           // 服务端关闭
constexpr const char* kEnvHello = "hello";       // 握手后服务端主动告知：各活跃 sid 的流快照
constexpr const char* kEnvResuming = "resuming"; // 一次补发开始（sid / from=补发起点 seq）
constexpr const char* kEnvResumed = "resumed";   // 一次补发结束（sid / to=补发到的最后 seq）
// 会话状态快照（**进程级广播**，不走 per-sid 订阅表）：{"t":"session_status","sessions":[{"sid":...,"st":1}]}
constexpr const char* kEnvSessionStatus = "session_status";

namespace detail {

// JSON 字符串转义（输出带引号的完整字面量）
inline std::string jsonQuote(const std::string& v) {
    std::string out;
    out.reserve(v.size() + 2);
    out.push_back('"');
    for (char c : v) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)(unsigned char)c);
                    out += buf;
                } else {
                    out.push_back(c);
                }
        }
    }
    out.push_back('"');
    return out;
}

// 跳空白
inline void skipWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
}

// 读 4 位十六进制（\uXXXX 后续）；成功时 i 前进 4 位
inline bool readHex4(const std::string& s, size_t& i, unsigned& out) {
    if (i + 4 > s.size()) return false;
    unsigned cp = 0;
    for (int k = 0; k < 4; ++k) {
        const char h = s[i + k];
        cp <<= 4;
        if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
        else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
        else return false;
    }
    i += 4;
    out = cp;
    return true;
}

// 按码点追加 UTF-8 字节
inline void appendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out.push_back((char)cp);
    } else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

// 解析一个 JSON 字符串字面量（i 指向起始引号）；成功时 i 停在结束引号之后
inline bool readJsonString(const std::string& s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        const char c = s[i++];
        if (c == '"') return true;
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (i >= s.size()) return false;
        const char e = s[i++];
        switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned cp = 0;
                if (!readHex4(s, i, cp)) return false;
                appendUtf8(out, cp);
                break;
            }
            default: out.push_back(e); break;
        }
    }
    return false;
}

// 跳过一个 JSON 值（对象/数组/字符串/数字/字面量）
inline bool skipJsonValue(const std::string& s, size_t& i) {
    skipWs(s, i);
    if (i >= s.size()) return false;
    const char c = s[i];
    if (c == '"') {
        std::string tmp;
        return readJsonString(s, i, tmp);
    }
    if (c == '{' || c == '[') {
        std::string stack;
        while (i < s.size()) {
            const char ch = s[i];
            if (ch == '"') {
                std::string tmp;
                if (!readJsonString(s, i, tmp)) return false;
                continue;
            }
            if (ch == '{' || ch == '[') {
                stack.push_back(ch == '{' ? '}' : ']');
                ++i;
                continue;
            }
            if (ch == '}' || ch == ']') {
                if (stack.empty() || stack.back() != ch) return false;
                stack.pop_back();
                ++i;
                if (stack.empty()) return true;
                continue;
            }
            ++i;
        }
        return false;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
    return true;
}

}  // namespace detail

// 取 JSON 顶层的 "t" 字段值；不是对象 / 没有 "t" / 解析失败 ⇒ 空串
inline std::string envelopeType(const std::string& json) {
    size_t i = 0;
    detail::skipWs(json, i);
    if (i >= json.size() || json[i] != '{') return "";
    ++i;
    while (true) {
        detail::skipWs(json, i);
        if (i >= json.size() || json[i] == '}') return "";
        if (json[i] != '"') return "";
        std::string key;
        if (!detail::readJsonString(json, i, key)) return "";
        detail::skipWs(json, i);
        if (i >= json.size() || json[i] != ':') return "";
        ++i;
        detail::skipWs(json, i);
        if (i < json.size() && json[i] == '"') {
            std::string val;
            if (!detail::readJsonString(json, i, val)) return "";
            if (key == "t") return val;
        } else if (!detail::skipJsonValue(json, i)) {
            return "";
        }
        detail::skipWs(json, i);
        if (i < json.size() && json[i] == ',') {
            ++i;
            continue;
        }
        return "";
    }
}

// ev 信封：{"t":"ev","sid":"<sid>","seq":<n>,"ev":<原 uipc 事件 JSON 对象>}
// sid: 会话 id；seq: 该 sid 下的事件序号；eventJson: 原样透传的事件 JSON
inline std::string makeEvent(const std::string& sid, long long seq, const std::string& eventJson) {
    std::string out = "{\"t\":\"ev\",\"sid\":";
    out += detail::jsonQuote(sid);
    out += ",\"seq\":";
    out += std::to_string(seq);
    out += ",\"ev\":";
    out += eventJson.empty() ? std::string("null") : eventJson;
    out += "}";
    return out;
}

// gap 信封：{"t":"gap","sid":"<sid>","from":<from>,"to":<to>}
// from: 缺口起点 seq；to: 缺口终点 seq
inline std::string makeGap(const std::string& sid, long long from, long long to) {
    std::string out = "{\"t\":\"gap\",\"sid\":";
    out += detail::jsonQuote(sid);
    out += ",\"from\":";
    out += std::to_string(from);
    out += ",\"to\":";
    out += std::to_string(to);
    out += "}";
    return out;
}

// sub 信封：{"t":"sub","sid":"<sid>"}
inline std::string makeSubscribe(const std::string& sid) {
    std::string out = "{\"t\":\"sub\",\"sid\":";
    out += detail::jsonQuote(sid);
    out += "}";
    return out;
}

// unsub 信封：{"t":"unsub","sid":"<sid>"}
inline std::string makeUnsubscribe(const std::string& sid) {
    std::string out = "{\"t\":\"unsub\",\"sid\":";
    out += detail::jsonQuote(sid);
    out += "}";
    return out;
}

// resume 信封：{"t":"resume","sid":"<sid>","since":<since>}
// since: 客户端已收到的最后一条 seq（要补发的是 seq > since）
inline std::string makeResume(const std::string& sid, long long since) {
    std::string out = "{\"t\":\"resume\",\"sid\":";
    out += detail::jsonQuote(sid);
    out += ",\"since\":";
    out += std::to_string(since);
    out += "}";
    return out;
}

// ping 信封：{"t":"ping"}
inline std::string makePing() { return "{\"t\":\"ping\"}"; }

// pong 信封：{"t":"pong"}
inline std::string makePong() { return "{\"t\":\"pong\"}"; }

// bye 信封：{"t":"bye"}（服务端要关闭连接时发）
inline std::string makeBye() { return "{\"t\":\"bye\"}"; }

// hello 信封：{"t":"hello","streams":{"<sid>":{"last":N,"round":M},...}}（streams 为空 = 无活跃流）
// 🔴 握手后服务端**主动**推这一帧：① 续传游标(last/round)⇒ 刷新后别把第一条事件当基线
//    (seq 跳号会被误当正常 ⇒ 静默丢事件)；② 订阅清单 ⇒ 切到后台会话时流式内容连续。
inline std::string makeHello(const std::unordered_map<std::string, StreamSnapshot>& streams) {
    std::string out = "{\"t\":\"hello\",\"streams\":{";
    bool first = true;
    for (const auto& kv : streams) {
        if (!first) out += ',';
        first = false;
        out += detail::jsonQuote(kv.first);
        out += ":{\"last\":";
        out += std::to_string(kv.second.last);
        out += ",\"round\":";
        out += std::to_string(kv.second.round);
        out += '}';
    }
    out += "}}";
    return out;
}

// resuming 信封：{"t":"resuming","sid":"...","from":N}
// 一次补发开始 ⇒ 客户端在此把游标**重置**到 from（补发起点），随后到达的帧按新事件处理。
// 🔴 必须有这个标记：等待补发期间可能已收到实时帧(游标被推到最新)⇒ 旧帧被幂等检查当重复丢掉。
inline std::string makeResuming(const std::string& sid, long long from) {
    return "{\"t\":\"resuming\",\"sid\":" + detail::jsonQuote(sid) +
           ",\"from\":" + std::to_string(from) + "}";
}

// session_status 信封：{"t":"session_status","sessions":[{"sid":"<cid>","st":1},...]}
// 🔴 一次性给出**正在对话**的会话（st=1）；不在表里 = 不在对话中 ⇒ 前端左栏据此画动态图标。
inline std::string makeSessionStatus(const std::vector<std::pair<std::string, int>>& items) {
    std::string out = "{\"t\":\"session_status\",\"sessions\":[";
    bool first = true;
    for (const auto& it : items) {
        if (!first) out += ',';
        first = false;
        out += "{\"sid\":" + detail::jsonQuote(it.first);
        out += ",\"st\":" + std::to_string(it.second);
        out += "}";
    }
    out += "]}";
    return out;
}

// resumed 信封：{"t":"resumed","sid":"...","to":N}
// 一次补发（resume）结束 ⇒ 客户端知道「这批补发到此为止」，之后是实时事件。
inline std::string makeResumed(const std::string& sid, long long to) {
    return "{\"t\":\"resumed\",\"sid\":" + detail::jsonQuote(sid) +
           ",\"to\":" + std::to_string(to) + "}";
}

}  // namespace ws
}  // namespace midware
