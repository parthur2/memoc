// utils/support/yaml_edit.h —— yaml 定点改写：只动指定键的块标量正文，其余原样保留
#pragma once

#include <string>
#include <vector>

// 设计要点（与 yaml_mini 的块标量口径必须一致，否则「读→写→读」会变形）：
//   ① yaml_mini.h 是**只读解析器**；设置页要改的是**文件本身**（compress.yaml 的
//      system / prompt 两段模板），改完要保留注释、其它参数、键序 ⇒ 不能「解析成对象
//      再序列化回去」（那会把注释全丢掉）⇒ 走「按行扫原文本 → 定位键 → 替换块正文 →
//      拼回原文本」这条路。
//   ② 块标量正文是**字面量**：行首的 '#' 是内容不是注释（用户模板里的 markdown 小标题靠它）。
//   ③ 块缩进：yaml_mini 去掉「首个非空行的缩进」，**行内多出来的缩进保留**（rel 语义）；
//      本文件读回时用同一套规则 ⇒ 读→写→读 结果不变。
//   ④ 适用范围：单文件、顶层键、块标量正文（覆盖 compress.yaml 的 system / prompt 足够）；
//      非块标量的值（`key: 123`）不在本文件职责内 —— 改它们请改 yaml_mini 或加新分支。
namespace memoc::util {

namespace yaml_edit_detail {

// 一行：raw = 整行原文（含前导缩进，不含行尾 \r）；content = 去前导空格后的内容。
struct Line {
    std::string raw;
    std::string content;
    int indent = 0;
};

// 一个文档：行集合 + 行尾风格 + 末尾是否有换行（用于**原样拼回**）。
struct Doc {
    std::vector<Line> lines;
    bool crlf = false;               // 原文件用 CRLF
    bool trailing_newline = true;    // 原文件以换行结尾
};

// 造一行（raw 不含行尾 \r）。
inline Line makeLine(const std::string& raw) {
    Line ln;
    ln.raw = raw;
    size_t n = 0;
    while (n < raw.size() && raw[n] == ' ') ++n;
    ln.indent = static_cast<int>(n);
    ln.content = raw.substr(n);
    return ln;
}

// 切行：保留每行原文（供原样拼回），同时算出缩进与去缩进后的内容。
// 🔴 文件以 '\n' 结尾时**不**再补一行空的 ⇒ 重建后不会凭空多出空行。
inline Doc splitDoc(const std::string& text) {
    Doc d;
    d.crlf = text.find("\r\n") != std::string::npos;
    d.trailing_newline = !text.empty() && text.back() == '\n';
    std::string cur;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i++];
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            d.lines.push_back(makeLine(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) {
        if (cur.back() == '\r') cur.pop_back();
        d.lines.push_back(makeLine(cur));
    }
    return d;
}

// 去掉首尾空白。
inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// 去掉行尾注释（只用来判断「值是不是块标量标记」；块标量正文本身不走这里）。
inline std::string stripComment(const std::string& s) {
    bool inS = false, inD = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (inS) { if (c == '\'') inS = false; continue; }
        if (inD) { if (c == '"') inD = false; continue; }
        if (c == '\'') { inS = true; continue; }
        if (c == '"') { inD = true; continue; }
        if (c == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {
            return s.substr(0, i);
        }
    }
    return s;
}

// 六个合法的块标量标记（`|` 字面 / `>` 折叠，各带 - 剥尾 / + 保留 / 无）。
inline bool isBlockMarker(const std::string& v) {
    return v == "|" || v == ">" || v == "|-" || v == ">-" || v == "|+" || v == ">+";
}

// 顶层键所在行下标；找不到 ⇒ -1。
// 只认**顶层**（indent==0）且键名逐字相等 ⇒ 不会误命中 `system_extra:` 或嵌套的同名键。
inline int findKeyLine(const std::vector<Line>& lines, const std::string& key) {
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].indent != 0) continue;
        const std::string& c = lines[i].content;
        const size_t colon = c.find(':');
        if (colon == std::string::npos) continue;
        if (trim(c.substr(0, colon)) != key) continue;
        return static_cast<int>(i);
    }
    return -1;
}

// 键所在行的值部分（冒号之后，去掉行尾注释与空白）。不是块标量 ⇒ 返回空串。
inline std::string blockMarkerOf(const std::vector<Line>& lines, int keyLine) {
    if (keyLine < 0 || keyLine >= static_cast<int>(lines.size())) return std::string();
    const std::string& c = lines[keyLine].content;
    const size_t colon = c.find(':');
    if (colon == std::string::npos) return std::string();
    const std::string v = trim(stripComment(c.substr(colon + 1)));
    return isBlockMarker(v) ? v : std::string();
}

// 块正文行区间 [begin, end) + 块缩进 bodyIndent。
// 口径与 yaml_mini::collectBlockLines 一致：吃到「非空行缩进 <= 键缩进」或「缩进 < 块缩进」为止。
// bodyEnd = 最后一个**非空**正文行的下一行（块尾的空行不算正文，写回时原样保留）。
inline void blockRange(const std::vector<Line>& lines, int keyLine, int* begin, int* end,
                       int* bodyIndent, int* bodyEnd) {
    const int keyIndent = lines[keyLine].indent;
    int b = keyLine + 1;
    int indent = -1;
    int lastNonEmpty = keyLine + 1;
    while (b < static_cast<int>(lines.size())) {
        const Line& ln = lines[b];
        if (ln.content.empty()) { ++b; continue; }
        if (ln.indent <= keyIndent) break;
        if (indent < 0) indent = ln.indent;
        if (ln.indent < indent) break;
        lastNonEmpty = b + 1;
        ++b;
    }
    if (begin) *begin = keyLine + 1;
    if (end) *end = b;
    if (bodyIndent) *bodyIndent = (indent < 0) ? (keyIndent + 2) : indent;
    if (bodyEnd) *bodyEnd = lastNonEmpty;
}

// 把新正文逐行加块缩进拼到 rebuilt 后面（空行不加空格 —— 与 yaml_mini 的「空行即空内容」口径一致）。
inline void appendBlockBody(std::string* rebuilt, const std::string& body, int bodyIndent,
                            const std::string& eol) {
    std::string b = body;
    if (!b.empty() && b.back() == '\n') b.pop_back();
    size_t pos = 0;
    while (pos <= b.size()) {
        const size_t nl = b.find('\n', pos);
        const std::string one = b.substr(pos, (nl == std::string::npos ? b.size() : nl) - pos);
        if (!one.empty()) {
            *rebuilt += std::string(static_cast<size_t>(bodyIndent), ' ');
            *rebuilt += one;
        }
        *rebuilt += eol;
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
}

}  // namespace yaml_edit_detail

// 读出顶层键 `key` 的块标量正文（**去掉块缩进**并保留行内多出的缩进，与 yaml_mini 同口径）。
// 不是块标量 / 键不存在 ⇒ false。
inline bool readBlockScalar(const std::string& text, const std::string& key, std::string* out) {
    using namespace yaml_edit_detail;
    const Doc d = splitDoc(text);
    const int keyLine = findKeyLine(d.lines, key);
    if (keyLine < 0) return false;
    if (blockMarkerOf(d.lines, keyLine).empty()) return false;
    int begin = 0, end = 0, bodyIndent = 0, bodyEnd = 0;
    blockRange(d.lines, keyLine, &begin, &end, &bodyIndent, &bodyEnd);
    std::string body;
    for (int i = begin; i < bodyEnd; ++i) {
        const Line& ln = d.lines[i];
        if (ln.content.empty()) { body += "\n"; continue; }
        const int rel = ln.indent - bodyIndent;
        body += std::string(static_cast<size_t>(rel > 0 ? rel : 0), ' ');
        body += ln.content;
        body += "\n";
    }
    if (out) *out = trim(body);
    return true;
}

// 用 `body` 替换顶层键 `key` 的块标量正文。
// 键名 / 块标量标记（|- 等）/ 正文缩进风格 / 行尾风格 / **文件里的其余全部内容与注释**原样保留。
// 键不存在或不是块标量 ⇒ false（err 说明原因）。
inline bool replaceBlockScalar(const std::string& text, const std::string& key,
                               const std::string& body, std::string* out, std::string* err) {
    using namespace yaml_edit_detail;
    const Doc d = splitDoc(text);
    const int keyLine = findKeyLine(d.lines, key);
    if (keyLine < 0) {
        if (err) *err = "yaml 里没有键 " + key;
        return false;
    }
    if (blockMarkerOf(d.lines, keyLine).empty()) {
        if (err) *err = "yaml 的 " + key + " 不是块标量（改不了块正文）";
        return false;
    }
    int begin = 0, end = 0, bodyIndent = 0, bodyEnd = 0;
    blockRange(d.lines, keyLine, &begin, &end, &bodyIndent, &bodyEnd);

    const std::string eol = d.crlf ? "\r\n" : "\n";
    std::string rebuilt;
    for (int i = 0; i <= keyLine; ++i) {
        rebuilt += d.lines[i].raw;
        rebuilt += eol;
    }
    appendBlockBody(&rebuilt, body, bodyIndent, eol);
    // 块尾的空行（原本就在文件里的）原样保留。
    for (int i = bodyEnd; i < end; ++i) {
        rebuilt += d.lines[i].raw;
        rebuilt += eol;
    }
    for (int i = end; i < static_cast<int>(d.lines.size()); ++i) {
        rebuilt += d.lines[i].raw;
        rebuilt += eol;
    }
    // 原文件末尾没有换行 ⇒ 重建后也不给它加（eol 可能是 1 字节的 "\n" 或 2 字节的 "\r\n"）。
    if (!d.trailing_newline && rebuilt.size() >= eol.size() &&
        rebuilt.compare(rebuilt.size() - eol.size(), eol.size(), eol) == 0) {
        rebuilt.resize(rebuilt.size() - eol.size());
    }
    if (out) *out = rebuilt;
    return true;
}

}  // namespace memoc::util
