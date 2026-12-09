// utils/support/section_text.cpp —— `<section tp=*>` 协议块解析实现（XML / JSON + 代码围栏容错）
// 归一口径：两种形态统一渲染成 XML；消费方只认一种形态。
#include "support/section_text.h"

#include <algorithm>
#include <cstdlib>

namespace memoc::util::section {
namespace {

constexpr const char* kSectionOpen  = "<section";
constexpr const char* kSectionClose = "</section>";
constexpr std::size_t kSectionCloseLen = 10;   // strlen("</section>")
constexpr const char* kStepOpen     = "<step";
constexpr std::size_t kNpos = std::string_view::npos;

bool isWs(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// ============ XML 属性解析 ============

std::size_t skipWs(std::string_view body, std::size_t pos) {
    while (pos < body.size() && isWs(body[pos])) ++pos;
    return pos;
}

std::size_t readToken(std::string_view body, std::size_t pos) {
    while (pos < body.size() && !isWs(body[pos]) && body[pos] != '=') ++pos;
    return pos;
}

bool isAsciiIdentStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isAsciiIdentChar(char c) {
    return isAsciiIdentStart(c) || (c >= '0' && c <= '9');
}

// 分隔符：空白或非 ASCII 字节(CJK / 全角标点 —— LLM 粘连时的真实现象)。
bool isSep(char c) {
    return isWs(c) || static_cast<unsigned char>(c) >= 0x80;
}

// 下一个属性 key 的起点:必须是纯 ASCII 标识符 + 紧跟 '=' + 前一个字符是分隔符。
bool nextAttrAt(std::string_view body, std::size_t pos) {
    if (pos >= body.size()) return false;
    if (!isAsciiIdentStart(body[pos])) return false;
    if (pos > 0 && !isSep(body[pos - 1])) return false;
    const std::size_t k = readToken(body, pos);
    if (k >= body.size() || body[k] != '=') return false;
    for (std::size_t i = pos; i < k; ++i)
        if (!isAsciiIdentChar(body[i])) return false;
    return true;
}

// `<tag …>` 的 `…` 部分 → 属性序列(key=value;value 到下一个 key 起点为止)。
void splitAttrs(std::string_view body,
                std::vector<std::pair<std::string, std::string>>& out) {
    out.clear();
    std::size_t i = 0;
    while (i < body.size()) {
        i = skipWs(body, i);
        if (i >= body.size()) break;
        const std::size_t ks = i;
        const std::size_t ke = readToken(body, i);
        if (ke >= body.size() || body[ke] != '=') {
            i = ke;
            while (i < body.size() && !isWs(body[i])) ++i;
            continue;
        }
        const std::string key(body.substr(ks, ke - ks));
        const std::size_t vs = ke + 1;
        std::size_t ve = vs;
        i = vs;
        while (i < body.size() && !nextAttrAt(body, i)) ++i;
        ve = i;
        while (ve > vs && isWs(body[ve - 1])) --ve;
        out.emplace_back(std::move(key), std::string(body.substr(vs, ve - vs)));
    }
}

std::string_view tagBody(std::string_view raw, std::size_t from) {
    const std::size_t close = raw.find('>', from);
    const std::size_t end = (close == std::string_view::npos) ? raw.size() : close;
    return raw.substr(from, end - from);
}

int toInt(std::string_view s) {
    if (s.empty()) return 0;
    return std::atoi(std::string(s).c_str());
}

std::string attrOf(const std::vector<std::pair<std::string, std::string>>& attrs,
                   const char* name) {
    for (const auto& kv : attrs)
        if (kv.first == name) return kv.second;
    return std::string();
}

// 属性值清洗:裁首尾空白 + 剥一层配对引号 + 还原 4 个基本 XML 实体。
std::string cleanAttrValue(std::string_view v) {
    auto trim = [](std::string_view s) {
        std::size_t b = 0, e = s.size();
        while (b < e && isWs(s[b])) ++b;
        while (e > b && isWs(s[e - 1])) --e;
        return s.substr(b, e - b);
    };
    v = trim(v);
    if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front())
        v = trim(v.substr(1, v.size() - 2));
    std::string out;
    out.reserve(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i] != '&') { out.push_back(v[i]); continue; }
        auto eat = [&](std::string_view ent, char c) {
            if (v.compare(i, ent.size(), ent) != 0) return false;
            out.push_back(c);
            i += ent.size() - 1;
            return true;
        };
        if (eat("&lt;", '<')) continue;
        if (eat("&gt;", '>')) continue;
        if (eat("&quot;", '"')) continue;
        if (eat("&amp;", '&')) continue;
        out.push_back('&');
    }
    return out;
}

// XML 文本转义(渲染归一 XML 时用)。
std::string xmlEscape(std::string_view v) {
    std::string out;
    out.reserve(v.size() + 8);
    for (char c : v) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            case '\n': out.push_back(' '); break;
            case '\r': break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

// ============ JSON 词法（最小扫描器,不做完整 JSON 解析） ============

bool isJsonWs(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

std::size_t skipJsonWs(std::string_view s, std::size_t i) {
    while (i < s.size() && isJsonWs(s[i])) ++i;
    return i;
}

// s[i]=='"' 起 → 闭合引号后一位(转义按 2 字节跳过);未闭合 → kNpos。
std::size_t skipJsonString(std::string_view s, std::size_t i) {
    if (i >= s.size() || s[i] != '"') return kNpos;
    ++i;
    while (i < s.size()) {
        if (s[i] == '\\') { i += 2; continue; }
        if (s[i] == '"') return i + 1;
        ++i;
    }
    return kNpos;
}

// 同类括号平衡(字符串感知);返回匹配 close 的后一位,未闭合 → kNpos。
std::size_t jsonBalancedEnd(std::string_view s, std::size_t start, char open, char close) {
    if (start >= s.size() || s[start] != open) return kNpos;
    int depth = 0;
    std::size_t i = start;
    while (i < s.size()) {
        const char c = s[i];
        if (c == '"') {
            const std::size_t e = skipJsonString(s, i);
            if (e == kNpos) return kNpos;
            i = e;
            continue;
        }
        if (c == open) ++depth;
        else if (c == close) {
            --depth;
            if (depth == 0) return i + 1;
        }
        ++i;
    }
    return kNpos;
}

// 值尾(不含分隔符);v 指向值首字符。
std::size_t skipJsonValue(std::string_view s, std::size_t v) {
    if (v >= s.size()) return v;
    if (s[v] == '"') { const auto e = skipJsonString(s, v); return e == kNpos ? s.size() : e; }
    if (s[v] == '{') { const auto e = jsonBalancedEnd(s, v, '{', '}'); return e == kNpos ? s.size() : e; }
    if (s[v] == '[') { const auto e = jsonBalancedEnd(s, v, '[', ']'); return e == kNpos ? s.size() : e; }
    std::size_t i = v;
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
    return i;
}

bool parseHex4(std::string_view q, std::size_t at, unsigned& cp) {
    cp = 0;
    for (int k = 0; k < 4; ++k) {
        if (at + k >= q.size()) return false;
        const char h = q[at + k];
        cp <<= 4;
        if (h >= '0' && h <= '9') cp |= unsigned(h - '0');
        else if (h >= 'a' && h <= 'f') cp |= unsigned(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F') cp |= unsigned(h - 'A' + 10);
        else return false;
    }
    return true;
}

void appendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

// JSON 字符串字面量(含两端引号)→ 内容(去转义)。
std::string jsonUnescape(std::string_view quoted) {
    std::string out;
    if (quoted.size() < 2) return out;
    const std::size_t end = quoted.size() - 1;
    std::size_t i = 1;
    while (i < end) {
        const char c = quoted[i];
        if (c != '\\') { out.push_back(c); ++i; continue; }
        if (i + 1 >= end) break;
        const char e = quoted[i + 1];
        switch (e) {
            case '"':  out.push_back('"');  i += 2; break;
            case '\\': out.push_back('\\'); i += 2; break;
            case '/':  out.push_back('/');  i += 2; break;
            case 'b':  out.push_back('\b'); i += 2; break;
            case 'f':  out.push_back('\f'); i += 2; break;
            case 'n':  out.push_back('\n'); i += 2; break;
            case 'r':  out.push_back('\r'); i += 2; break;
            case 't':  out.push_back('\t'); i += 2; break;
            case 'u': {
                unsigned cp = 0;
                if (i + 5 >= end || !parseHex4(quoted, i + 2, cp) ||
                    (cp >= 0xD800 && cp <= 0xDFFF)) {
                    out += "\\u";
                    i += 2;
                    break;
                }
                appendUtf8(out, cp);
                i += 6;
                break;
            }
            default: out.push_back(e); i += 2; break;
        }
    }
    return out;
}

// 对象区间 [b,e) 内找 key → 值区间 [*vs,*ve);找不到 / 畸形 → false。
bool jsonMember(std::string_view s, std::size_t b, std::size_t e, std::string_view key,
                std::size_t* vs, std::size_t* ve) {
    std::size_t i = b;
    while (i < e) {
        i = skipJsonWs(s, i);
        if (i >= e) return false;
        if (s[i] == ',') { ++i; continue; }
        if (s[i] != '"') return false;
        const std::size_t ke = skipJsonString(s, i);
        if (ke == kNpos) return false;
        const std::string k = jsonUnescape(s.substr(i, ke - i));
        const std::size_t c = skipJsonWs(s, ke);
        if (c >= e || s[c] != ':') return false;
        const std::size_t v  = skipJsonWs(s, c + 1);
        const std::size_t ve_ = skipJsonValue(s, v);
        if (k == key) {
            if (vs) *vs = v;
            if (ve) *ve = (ve_ > e ? e : ve_);
            return true;
        }
        i = ve_;
    }
    return false;
}

// 数组区间 [b,e)(不含两端方括号)逐元素回调值区间。
template <typename F>
void jsonArrayEach(std::string_view s, std::size_t b, std::size_t e, F fn) {
    std::size_t i = b;
    while (i < e) {
        i = skipJsonWs(s, i);
        if (i >= e) break;
        if (s[i] == ',') { ++i; continue; }
        const std::size_t ve_ = skipJsonValue(s, i);
        fn(i, ve_ > e ? e : ve_);
        i = ve_;
    }
}

// ============ 协议块定位 ============

// `{` 起是否是 JSON 协议块:跳过空白后是 "section" / "tp" 键,且其后是 ':'。
bool jsonSectionStartAt(std::string_view c, std::size_t brace) {
    std::size_t i = skipJsonWs(c, brace + 1);
    if (i >= c.size() || c[i] != '"') return false;
    const std::size_t e = skipJsonString(c, i);
    if (e == kNpos) return false;
    const std::string_view key(c.data() + i + 1, e - i - 2);
    if (key != "section" && key != "tp") return false;
    i = skipJsonWs(c, e);
    return i < c.size() && c[i] == ':';
}

// 下一个协议块起点(XML `<section` 或 JSON `{"section"…`);无 → kNpos。
std::size_t findBlockStart(std::string_view c, std::size_t from) {
    for (std::size_t i = from; i < c.size(); ++i) {
        if (c[i] == '<' && c.compare(i, 8, kSectionOpen) == 0) {
            // <section 后必须是空白 / '>' / '/' —— 挡 <sectionfoo>。
            if (i + 8 == c.size()) return i;
            const char next = c[i + 8];
            if (isWs(next) || next == '>' || next == '/') return i;
        }
        if (c[i] == '{' && jsonSectionStartAt(c, i)) return i;
    }
    return kNpos;
}

// start 处的块是否已闭合;闭合 → *end = 块尾后一位。
bool blockEndAt(std::string_view c, std::size_t start, std::size_t* end) {
    if (c[start] == '<') {
        const std::size_t e = c.find(kSectionClose, start);
        if (e == kNpos) return false;
        *end = e + kSectionCloseLen;
        return true;
    }
    const std::size_t e = jsonBalancedEnd(c, start, '{', '}');
    if (e == kNpos) return false;
    *end = e;
    return true;
}

// 全部已闭合协议块的 [begin,end) 区间(按出现顺序);未闭合的尾部留待下一片。
std::vector<std::pair<std::size_t, std::size_t>> collectBlockSpans(
    std::string_view content) {
    std::vector<std::pair<std::size_t, std::size_t>> out;
    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t s = findBlockStart(content, pos);
        if (s == kNpos) break;
        std::size_t end = 0;
        if (!blockEndAt(content, s, &end)) { pos = s + 1; continue; }
        out.emplace_back(s, end);
        pos = end;
    }
    return out;
}

// ============ 块解析 ============

// XML 块 → Block(tp 为空 = 无效块)。
bool parseXmlBlock(std::string_view raw, Block& out) {
    const std::size_t s = raw.find(kSectionOpen);
    if (s == std::string_view::npos) return false;
    std::vector<std::pair<std::string, std::string>> attrs;
    splitAttrs(tagBody(raw, s + 8), attrs);
    const std::string tp = cleanAttrValue(attrOf(attrs, "tp"));
    if (tp.empty()) return false;
    out = Block{};
    out.tp = tp;
    for (auto& kv : attrs) out.attrs.emplace_back(kv.first, cleanAttrValue(kv.second));
    // 扫描块内 <step>
    std::size_t pos = s;
    while (pos < raw.size()) {
        const std::size_t st = raw.find(kStepOpen, pos);
        if (st == std::string_view::npos) break;
        const std::size_t bodyStart = st + 5;
        const std::size_t close = raw.find('>', bodyStart);
        if (close == std::string_view::npos) break;
        std::vector<std::pair<std::string, std::string>> stepAttrs;
        splitAttrs(raw.substr(bodyStart, close - bodyStart), stepAttrs);
        Step stp;
        stp.index       = toInt(cleanAttrValue(attrOf(stepAttrs, "index")));
        stp.title       = cleanAttrValue(attrOf(stepAttrs, "title"));
        stp.description = cleanAttrValue(attrOf(stepAttrs, "description"));
        stp.status      = cleanAttrValue(attrOf(stepAttrs, "status"));
        out.steps.push_back(std::move(stp));
        const std::size_t stepEnd = raw.find("</step>", close);
        pos = (stepEnd == std::string_view::npos) ? close + 1 : stepEnd + 7;
    }
    return true;
}

// 取 JSON 对象的字符串成员;命中则写入 dst。
void takeStringMember(std::string_view raw, std::size_t b, std::size_t e,
                      const char* key, std::string* dst) {
    std::size_t p = 0, q = 0;
    if (jsonMember(raw, b, e, key, &p, &q) && p < raw.size() && raw[p] == '"')
        *dst = jsonUnescape(raw.substr(p, q - p));
}

// JSON 块的 steps 数组 → out.steps。
void takeSteps(std::string_view raw, std::size_t b, std::size_t e, Block& out) {
    std::size_t a = 0, c = 0;
    if (!jsonMember(raw, b, e, "steps", &a, &c) || a >= raw.size() || raw[a] != '[') return;
    int seq = 0;
    jsonArrayEach(raw, a + 1, (c > a + 1 ? c - 1 : c), [&](std::size_t es, std::size_t ee) {
        ++seq;
        if (es >= raw.size() || raw[es] != '{' || ee <= es + 1) return;
        const std::size_t ib = es + 1, ie = ee - 1;
        Step st;
        st.index = seq;
        std::size_t x = 0, y = 0;
        if (jsonMember(raw, ib, ie, "index", &x, &y)) {
            const int n = toInt(raw.substr(x, y - x));
            if (n > 0) st.index = n;
        }
        takeStringMember(raw, ib, ie, "title", &st.title);
        takeStringMember(raw, ib, ie, "description", &st.description);
        takeStringMember(raw, ib, ie, "status", &st.status);
        out.steps.push_back(std::move(st));
    });
}

// JSON 块 → Block;失败 → false。
bool parseJsonBlock(std::string_view raw, Block& out) {
    const std::size_t close = jsonBalancedEnd(raw, 0, '{', '}');
    if (close == kNpos) return false;
    const std::size_t begin = 1, end = close - 1;
    if (end <= begin) return false;
    std::size_t vs = 0, ve = 0;
    if (!jsonMember(raw, begin, end, "section", &vs, &ve) &&
        !jsonMember(raw, begin, end, "tp", &vs, &ve)) return false;
    const std::string tp = cleanAttrValue(
        (vs < raw.size() && raw[vs] == '"') ? jsonUnescape(raw.substr(vs, ve - vs))
                                           : std::string(raw.substr(vs, ve - vs)));
    if (tp.empty()) return false;
    out = Block{};
    out.tp = tp;
    out.attrs.emplace_back("tp", tp);
    std::string title;
    takeStringMember(raw, begin, end, "title", &title);
    if (!title.empty()) out.attrs.emplace_back("title", title);
    takeSteps(raw, begin, end, out);
    return true;
}

// 块原文(XML 或 JSON)→ Block;tp 为空 → false。
bool parseBlock(std::string_view raw, Block& out) {
    out = Block{};
    if (!raw.empty() && raw.front() == '{') return parseJsonBlock(raw, out);
    return parseXmlBlock(raw, out);
}

// Block → 归一 XML 原文(两种形态的唯一存储形态)。
std::string renderBlockXml(const Block& b) {
    std::string x = "<section tp=" + xmlEscape(b.tp);
    for (const auto& kv : b.attrs) {
        if (kv.first == "tp" || kv.second.empty()) continue;
        x += " " + kv.first + "=" + xmlEscape(kv.second);
    }
    x += ">";
    for (const auto& st : b.steps) {
        x += "<step index=" + std::to_string(st.index);
        if (!st.title.empty())       x += " title=" + xmlEscape(st.title);
        if (!st.description.empty()) x += " description=" + xmlEscape(st.description);
        if (!st.status.empty())      x += " status=" + xmlEscape(st.status);
        x += "></step>";
    }
    x += "</section>";
    return x;
}

// ============ 代码围栏 ============

// 一段 markdown 代码围栏(```lang … ``` 或 ~~~lang … ~~~)。
struct Fence {
    std::size_t begin = 0;       // 起始标记行首
    std::size_t open_end = 0;    // 起始标记行尾(含换行)
    std::size_t close_begin = 0; // 结束标记行首
    std::size_t end = 0;         // 结束标记行尾(含换行);未闭合 = 串尾
    char        marker = 0;
    bool        closed = false;
};

// 行首围栏标记:连续 >=3 个 ` 或 ~;返回标记字符,个数写入 *count;无 → 0。
char fenceMarker(std::string_view line, std::size_t* count) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i >= line.size()) return 0;
    const char m = line[i];
    if (m != '`' && m != '~') return 0;
    std::size_t n = 0;
    while (i < line.size() && line[i] == m) { ++n; ++i; }
    if (n < 3) return 0;
    *count = n;
    return m;
}

// 全部代码围栏区间;未闭合的围栏 end = 串尾。
std::vector<Fence> findFences(std::string_view text) {
    std::vector<Fence> out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t lineEnd = text.find('\n', pos);
        const std::size_t lineStop = (lineEnd == kNpos) ? text.size() : lineEnd;
        std::size_t n = 0;
        const char m = fenceMarker(text.substr(pos, lineStop - pos), &n);
        if (m == 0) {
            pos = (lineEnd == kNpos) ? text.size() : lineEnd + 1;
            continue;
        }
        Fence f;
        f.begin = pos;
        f.marker = m;
        f.open_end = (lineEnd == kNpos) ? text.size() : lineEnd + 1;
        std::size_t scan = f.open_end;
        std::size_t closeStart = kNpos, closeStop = kNpos;
        while (scan < text.size()) {
            const std::size_t e = text.find('\n', scan);
            const std::size_t stop = (e == kNpos) ? text.size() : e;
            std::size_t n2 = 0;
            if (fenceMarker(text.substr(scan, stop - scan), &n2) == m && n2 >= n) {
                closeStart = scan;
                closeStop = stop;
                break;
            }
            scan = (e == kNpos) ? text.size() : e + 1;
        }
        if (closeStart == kNpos) {
            f.end = text.size();
            f.closed = false;
        } else {
            f.close_begin = closeStart;
            f.end = (closeStop < text.size()) ? closeStop + 1 : text.size();
            f.closed = true;
        }
        out.push_back(f);
        pos = f.end;
    }
    return out;
}

}  // namespace

// ============ 对外 API ============

std::vector<Block> parseAll(std::string_view text) {
    std::vector<Block> out;
    for (const auto& span : collectBlockSpans(text)) {
        Block b;
        if (parseBlock(text.substr(span.first, span.second - span.first), b)) {
            b.raw = renderBlockXml(b);
            out.push_back(std::move(b));
        }
    }
    return out;
}

Block parseTaskSteps(std::string_view text) {
    for (auto& b : parseAll(text))
        if (b.tp == "tasksteps") return b;
    return Block{};
}

std::string extractAll(std::string_view text) {
    std::string out;
    for (const auto& b : parseAll(text)) {
        out += b.raw;
        out += "\n";
    }
    return out;
}

std::string parseTitle(std::string_view text) {
    for (const auto& b : parseAll(text)) {
        if (b.tp != "settitle") continue;
        for (const auto& kv : b.attrs)
            if (kv.first == "title") return kv.second;
    }
    return std::string();
}

std::string stripAll(std::string_view text) {
    const auto fences = findFences(text);
    const auto spans = collectBlockSpans(text);
    // 删除区间:协议块本身;块在**闭合**围栏里时,连围栏标记一起删(围栏内其余正文保留)。
    std::vector<std::pair<std::size_t, std::size_t>> drop;
    for (const auto& sp : spans) {
        Block b;
        if (!parseBlock(text.substr(sp.first, sp.second - sp.first), b)) continue;
        // 认不出的块(无 tp)不剥,原文保留
        if (b.tp.empty()) continue;
        drop.emplace_back(sp.first, sp.second);
        for (const auto& f : fences) {
            if (sp.first < f.begin || sp.first >= f.end) continue;
            if (f.closed) {
                // 闭合围栏：起始标记行 + 结束标记行一起删
                drop.emplace_back(f.begin, f.open_end);
                drop.emplace_back(f.close_begin, f.end);
            }
            break;
        }
    }
    if (drop.empty()) return std::string(text);
    // 合并区间(排序 + 跳过重叠)后按段拼接。
    std::sort(drop.begin(), drop.end());
    std::string out;
    out.reserve(text.size());
    std::size_t cur = 0;
    for (const auto& d : drop) {
        if (d.second <= cur) continue;
        if (d.first > cur) out.append(text.substr(cur, d.first - cur));
        cur = d.second;
    }
    out.append(text.substr(cur));
    return out;
}

}  // namespace memoc::util::section
