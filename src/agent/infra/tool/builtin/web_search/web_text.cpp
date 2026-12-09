// builtin/web_search/web_text.cpp —— HTML 取文本（纯函数）
#include "infra/tool/builtin/web_search/web_text.h"

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace agent::infra::builtin::web {

namespace {

/// 去掉成对标签的内容（script/style/noscript/head 之类）。
/// 参数：html = 输入；tag = 标签名（小写）。
std::string dropElement(const std::string& html, const std::string& tag) {
    std::string out;
    std::string lower;
    lower.reserve(html.size());
    for (char c : html) lower += (char)std::tolower((unsigned char)c);
    const std::string open = "<" + tag;
    const std::string close = "</" + tag;
    size_t pos = 0;
    while (pos < html.size()) {
        size_t s = lower.find(open, pos);
        if (s == std::string::npos) { out.append(html, pos, std::string::npos); break; }
        size_t sEnd = lower.find('>', s);
        if (sEnd == std::string::npos) { out.append(html, pos, std::string::npos); break; }
        size_t e = lower.find(close, sEnd);
        if (e == std::string::npos) { out.append(html, pos, std::string::npos); break; }
        size_t eEnd = lower.find('>', e);
        if (eEnd == std::string::npos) eEnd = html.size() - 1;
        out.append(html, pos, s - pos);
        pos = eEnd + 1;
    }
    return out;
}

/// 数字实体转 UTF-8（十进制 / 十六进制）。
/// 参数：cp = 码点；out = 出参。
void appendCodepoint(std::string& out, unsigned int cp) {
    if (cp < 0x80) { out += (char)cp; return; }
    if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
        return;
    }
    if (cp < 0x10000) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
        return;
    }
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
}

/// 截断到 maxChars 个 UTF-8 字符（不切坏多字节序列）。
/// 参数：s = 原文；maxChars = 字符上限。
std::string truncateCharsImpl(const std::string& s, int maxChars) {
    if (maxChars <= 0) return s;
    int count = 0;
    size_t i = 0;
    while (i < s.size() && count < maxChars) {
        unsigned char c = (unsigned char)s[i];
        size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
        if (i + len > s.size()) break;
        i += len;
        ++count;
    }
    if (i >= s.size()) return s;
    return s.substr(0, i) + "…";
}

}  // namespace

std::string truncateChars(const std::string& s, int maxChars) {
    return truncateCharsImpl(s, maxChars);
}

std::string decodeEntities(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        size_t semi = s.find(';', i + 1);
        if (semi == std::string::npos || semi - i > 12) { out += s[i]; continue; }
        std::string ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") out += '&';
        else if (ent == "lt") out += '<';
        else if (ent == "gt") out += '>';
        else if (ent == "quot") out += '"';
        else if (ent == "apos" || ent == "#39") out += '\'';
        else if (ent == "nbsp") out += ' ';
        else if (!ent.empty() && ent[0] == '#') {
            unsigned int cp = 0;
            if (ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X'))
                cp = (unsigned)strtoul(ent.c_str() + 2, nullptr, 16);
            else
                cp = (unsigned)strtoul(ent.c_str() + 1, nullptr, 10);
            if (cp == 0) { out += s[i]; continue; }
            appendCodepoint(out, cp);
        } else {
            out += s[i];
            continue;
        }
        i = semi;
    }
    return out;
}

std::string stripTags(const std::string& html) {
    std::string s = dropElement(html, "script");
    s = dropElement(s, "style");
    s = dropElement(s, "noscript");
    std::string out;
    out.reserve(s.size());
    bool inComment = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (inComment) {
            if (s[i] == '>' && i >= 2 && s[i - 1] == '-' && s[i - 2] == '-') inComment = false;
            continue;
        }
        if (s[i] == '<' && i + 3 < s.size() && s.compare(i, 4, "<!--") == 0) {
            inComment = true;
            ++i;
            continue;
        }
        if (s[i] == '<') {
            while (i < s.size() && s[i] != '>') ++i;
            out += ' ';
            continue;
        }
        out += s[i];
    }
    std::string decoded = decodeEntities(out);
    std::string collapsed;
    bool space = true;
    for (char c : decoded) {
        unsigned char u = (unsigned char)c;
        if (u == '\n' || u == '\r' || u == '\t' || u == ' ') {
            if (!space) { collapsed += ' '; space = true; }
            continue;
        }
        space = false;
        collapsed += c;
    }
    size_t b = collapsed.find_first_not_of(' ');
    if (b == std::string::npos) return std::string();
    size_t e = collapsed.find_last_not_of(' ');
    return collapsed.substr(b, e - b + 1);
}

PageText extractPageText(const std::string& html, int maxChars) {
    PageText out;
    size_t t = html.find("<title");
    if (t != std::string::npos) {
        size_t ts = html.find('>', t);
        size_t te = html.find("</title>", ts == std::string::npos ? t : ts);
        if (ts != std::string::npos && te != std::string::npos)
            out.title = stripTags(html.substr(ts + 1, te - ts - 1));
    }
    if (out.title.empty()) {
        size_t h = html.find("<h1");
        if (h != std::string::npos) {
            size_t hs = html.find('>', h);
            size_t he = html.find("</h1>", hs == std::string::npos ? h : hs);
            if (hs != std::string::npos && he != std::string::npos)
                out.title = stripTags(html.substr(hs + 1, he - hs - 1));
        }
    }
    std::string s = dropElement(html, "script");
    s = dropElement(s, "style");
    s = dropElement(s, "noscript");
    s = dropElement(s, "head");
    s = dropElement(s, "nav");
    s = dropElement(s, "footer");
    s = dropElement(s, "aside");
    s = dropElement(s, "form");
    out.text = truncateChars(stripTags(s), maxChars);
    return out;
}

}  // namespace agent::infra::builtin::web
