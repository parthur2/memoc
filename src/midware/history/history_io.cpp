// history_io.cpp — JSONL 读取实现（F1 历史落盘的**读兼容**侧）
#include "history_io.h"
#include "../_util/midware.h"   // WriteErrorLog（midware 命名空间内公开）
#include "support/path_util.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace midware {

namespace {

// 把字符串解析为 int64（十进制；首尾空白忽略）。失败返回 0。
// 用于 fromJsonl 解析 "at_ms" 字段；不抛。
std::int64_t parseInt64(const std::string& s) {
    if (s.empty()) return 0;
    try {
        size_t consumed = 0;
        std::string t = s;
        while (!t.empty() && (t.front() == ' ' || t.front() == '\t' || t.front() == '\r' || t.front() == '\n')) t.erase(0, 1);
        while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r' || t.back() == '\n')) t.pop_back();
        long long v = std::stoll(t, &consumed);
        if (consumed == 0) return 0;
        return (std::int64_t)v;
    } catch (...) {
        return 0;
    }
}

// 从一段 JSON 子串里取 key 对应的 string 值（最简解析：不处理嵌套 / 转义反斜杠外的复杂情形）。
// 仅用于本文件可控的 JSONL 行解析（"role" / "text" 字段）。找不到 / 解析失败返回空。
// 实现要点：find("\"key\"") → 跳过空白 → ':' → 跳过空白 → '"' 起点 → 找下一个未转义 '"'。
std::string jsonStrField(const std::string& j, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    auto p = j.find(needle);
    if (p == std::string::npos) return {};
    p += needle.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) ++p;
    if (p >= j.size() || j[p] != ':') return {};
    ++p;
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) ++p;
    if (p >= j.size() || j[p] != '"') return {};
    ++p;
    std::string out;
    out.reserve(32);
    while (p < j.size() && j[p] != '"') {
        if (j[p] == '\\' && p + 1 < j.size()) {
            char esc = j[p + 1];
            switch (esc) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    if (p + 5 < j.size()) {
                        out += '?';
                        p += 4;
                    }
                    break;
                }
                default: out += esc; break;
            }
            p += 2;
        } else {
            out += j[p++];
        }
    }
    return out;
}

// ==================== loadSessionHistory 业务边界 helper ====================
// 仅本 TU 匿名 namespace 私有；不导出到 history_io.h。
// 拆分理由：loadSessionHistory 真函数控制在 ≤50 行；行读取 / 单行解析 / 尾段截断
// 各自单一职责，方便后续单独加诊断 / 单测。

// 解析一行：去掉尾部 \r / 空行跳过 / fromJsonl 解析；成功 push_back，失败 bad++。
// 保持原 loadSessionHistory 内部对坏行的所有处理（不抛、不影响后续行）。
void appendParsedLine(const std::string& line, std::vector<ChatTurn>& out, int& bad) {
    std::string s = line;
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
    if (s.empty()) return;
    try {
        auto t = fromJsonl(s);
        if (t) {
            out.push_back(std::move(*t));
        } else {
            ++bad;
        }
    } catch (...) {
        ++bad;
    }
}

// 遍历 ifstream 全部行；遇到首个坏行记一次 error.log（避免一个烂文件刷屏）。
// 返回值：本次读到的坏行计数（与原 loadSessionHistory 内嵌循环同语义）。
int loadHistoryLines(std::ifstream& f, const std::string& path, std::vector<ChatTurn>& out) {
    std::string line;
    int bad = 0;
    bool badLogged = false;
    while (std::getline(f, line)) {
        appendParsedLine(line, out, bad);
        if (bad > 0 && !badLogged) {
            WriteErrorLog("history_io loadSessionHistory 跳过坏行 path=%s", path.c_str());
            badLogged = true;
        }
    }
    return bad;
}

// 按 "最近 maxTurns 条" 截断：保留尾段。maxTurns <= 0 或 size <= maxTurns 时不动。
void trimHistory(std::vector<ChatTurn>& out, int maxTurns) {
    if (maxTurns > 0 && (int)out.size() > maxTurns) {
        out.erase(out.begin(), out.end() - maxTurns);
    }
}

} // namespace (anonymous)

std::optional<ChatTurn> fromJsonl(const std::string& line) {
    try {
        std::string role = jsonStrField(line, "role");
        std::string text = jsonStrField(line, "text");
        if (role.empty()) return std::nullopt;
        if (role != "user" && role != "assistant") return std::nullopt;
        std::int64_t at_ms = 0;
        std::string k = "\"at_ms\"";
        auto p = line.find(k);
        if (p != std::string::npos) {
            p += k.size();
            while (p < line.size() && (line[p] == ' ' || line[p] == '\t' || line[p] == '\r' || line[p] == '\n')) ++p;
            if (p < line.size() && line[p] == ':') {
                ++p;
                while (p < line.size() && (line[p] == ' ' || line[p] == '\t' || line[p] == '\r' || line[p] == '\n')) ++p;
                size_t start = p;
                while (p < line.size() && (line[p] == '-' || line[p] == '+' ||
                       (line[p] >= '0' && line[p] <= '9'))) ++p;
                if (p > start) at_ms = parseInt64(line.substr(start, p - start));
            }
        }
        ChatTurn t;
        t.role = std::move(role);
        t.text = std::move(text);
        t.at_ms = at_ms;
        return t;
    } catch (...) {
        return std::nullopt;
    }
}

// ==================== 单 session 读取 ====================
std::vector<ChatTurn> loadSessionHistory(const std::string& path, int maxTurns) {
    std::vector<ChatTurn> out;
    try {
        std::error_code ec;
        if (!std::filesystem::exists(memoc::util::utf8Path(path), ec)) return out;
        std::ifstream f(path, std::ios::binary);
        if (!f) return out;
        loadHistoryLines(f, path, out);
        trimHistory(out, maxTurns);
        return out;
    } catch (const std::exception& e) {
        WriteErrorLog("history_io loadSessionHistory 异常 path=%s : %s", path.c_str(), e.what());
        return out;
    } catch (...) {
        WriteErrorLog("history_io loadSessionHistory 未知异常 path=%s", path.c_str());
        return out;
    }
}

} // namespace midware
