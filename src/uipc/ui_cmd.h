// ui_cmd.h —— 父子进程共用的命令通道（TUI → 子进程，header-only，零依赖）
#pragma once

#include <string>
#include <string_view>

namespace agent::uipc {

// ---------- 命令名（5 种）----------
inline constexpr const char* kCmdSay      = "say";       // say <文本>   投喂一条用户消息，跑一轮
inline constexpr const char* kCmdCancel   = "cancel";    // 中断当前轮（等价于 esc）
inline constexpr const char* kCmdExit     = "exit";      // 刷盘并退出子进程
inline constexpr const char* kCmdPing     = "ping";      // 探活（TUI 用它判「子进程就绪」）
// 权限闸：父进程对 perm_req 的应答。子进程**在执行工具途中**读它（同一根 stdin，
// 没有第二个读者）⇒ 这条必须在子进程的 stdin 循环里被识别，见 agent_cli.cpp。
inline constexpr const char* kCmdPermResp = "perm_resp";  // perm_resp <请求id> <allow|always|deny>

struct ParsedCmd {
    std::string name;   // 空 = 无法解析，调用方忽略该行（绝不抛）
    std::string arg;    // 其余全部内容（已把 "\n" 还原成真换行）
    bool valid = false;
};

// 把正文里的真换行转义成字面 "\n"，并把字面 "\" 转义成 "\\"，保证「一行一命令」。
inline std::string escapeArg(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

inline std::string unescapeArg(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (n == 'n') out += '\n';
            else if (n == 'r') out += '\r';
            else if (n == '\\') out += '\\';
            else { out += '\\'; out += n; }
        } else {
            out += s[i];
        }
    }
    return out;
}

// 解析一行（去尾随 \r\n；失败返回 valid=false，绝不 throw）
inline ParsedCmd parseCmd(std::string_view line_sv) {
    ParsedCmd c;
    std::string s(line_sv);
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
    if (s.empty()) return c;
    size_t sp = s.find(' ');
    std::string name = (sp == std::string::npos) ? s : s.substr(0, sp);
    std::string arg  = (sp == std::string::npos) ? std::string() : s.substr(sp + 1);
    if (name != kCmdSay && name != kCmdCancel && name != kCmdExit && name != kCmdPing &&
        name != kCmdPermResp) return c;
    c.name  = name;
    c.arg   = unescapeArg(arg);
    c.valid = true;
    return c;
}

// perm_resp 的参数是**两个**用空格分隔的 token：<请求id> <allow|always|deny>。
// 请求 id 由发射侧保证不含空格（自增十进制），故第一个空格就是分界。
inline bool splitPermResp(std::string_view arg, std::string& id, std::string& choice) {
    const size_t sp = arg.find(' ');
    if (sp == std::string_view::npos) { id.clear(); choice.clear(); return false; }
    id.assign(arg.substr(0, sp));
    std::string c(arg.substr(sp + 1));
    while (!c.empty() && (c.back() == ' ' || c.back() == '\r' || c.back() == '\n')) c.pop_back();
    while (!c.empty() && c.front() == ' ') c.erase(c.begin());
    choice = c;
    return !id.empty() && !choice.empty();
}

inline std::string encodeSay(std::string_view text) {
    return std::string(kCmdSay) + " " + escapeArg(text) + "\n";
}

inline std::string encodeCancel() { return std::string(kCmdCancel) + "\n"; }
inline std::string encodeExit()   { return std::string(kCmdExit) + "\n"; }
inline std::string encodePing()   { return std::string(kCmdPing) + "\n"; }

// 父进程对 perm_req 的应答。choice 只取 allow | always | deny（其余按 deny 处理，
// 由消费侧兜底 —— 这里不校验，保持「一行一命令」的极简编码）。
inline std::string encodePermResp(std::string_view id, std::string_view choice) {
    return std::string(kCmdPermResp) + " " + std::string(id) + " " + std::string(choice) + "\n";
}

}  // namespace agent::uipc
