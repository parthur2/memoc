// utils/support/text_util.cpp —— 字符串与编码工具实现（零依赖，仅 Windows 分支引 windows.h）。
#include "support/text_util.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace memoc::util {

std::wstring utf8ToWide(const std::string& s) {
#ifdef _WIN32
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
#else
    return {};
#endif
}

std::string wideToUtf8(const std::wstring& w) {
#ifdef _WIN32
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string u((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &u[0], n, nullptr, nullptr);
    return u;
#else
    return {};
#endif
}

namespace {

// UTF-8 序列长度（按首字节判定）；非法首字节返回 0。
int utf8SeqLen(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 0;
}

// 尾部不完整字节数：UTF-8 看被切断的多字节序列，系统代码页（GBK 等）看双字节字符的首字节。
size_t pendingTail(const std::string& buf) {
    const size_t n = buf.size();
    if (n == 0) return 0;
    // 整段合法：没有半截字符
    if (isValidUtf8(buf)) return 0;
    for (size_t tail = 1; tail <= 3 && tail < n; ++tail) {
        // UTF-8 序列被切断
        if (isValidUtf8(buf.substr(0, n - tail))) return tail;
    }
    const unsigned char last = (unsigned char)buf[n - 1];
    // 末字节是 ASCII，完整
    if (last < 0x81) return 0;
    // 末字节是双字节次字节，完整
    if (n >= 2 && (unsigned char)buf[n - 2] >= 0x81) return 0;
    return 1;
}

}  // namespace

bool isValidUtf8(std::string_view s) {
    const unsigned char* p = (const unsigned char*)s.data();
    size_t n = s.size();
    for (size_t i = 0; i < n;) {
        const int len = utf8SeqLen(p[i]);
        if (len == 0 || i + (size_t)len > n) return false;
        uint32_t cp = 0;
        if (len == 1) {
            cp = p[i];
        } else {
            cp = (uint32_t)(p[i] & (0xFF >> (len + 1)));
            for (int k = 1; k < len; ++k) {
                if ((p[i + k] & 0xC0) != 0x80) return false;
                cp = (cp << 6) | (uint32_t)(p[i + k] & 0x3F);
            }
        }
        // 过长编码 / 代理区 / 越界码点
        if (len == 2 && cp < 0x80) return false;
        if (len == 3 && cp < 0x800) return false;
        if (len == 4 && cp < 0x10000) return false;
        if (cp > 0x10FFFF) return false;
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        i += (size_t)len;
    }
    return true;
}

std::string bytesToUtf8(std::string_view raw) {
    if (raw.empty()) return {};
    // 🔴 UTF-16 BOM（FF FE / FE FF）优先：这类字节不是合法 UTF-8，
    //    落到下面的系统代码页分支会被按 GBK 解释 ⇒ 整篇乱码。
    if (raw.size() >= 2) {
        const unsigned char b0 = (unsigned char)raw[0];
        const unsigned char b1 = (unsigned char)raw[1];
        if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF)) {
            return utf16BomToUtf8(raw);
        }
    }
    if (isValidUtf8(raw)) return std::string(raw);
#ifdef _WIN32
    // Windows：cmd.exe 输出用 OEM 代码页，程序自身输出多用 ANSI 代码页，两个都试。
    const int cps[2] = {GetOEMCP(), GetACP()};
    for (int cp : cps) {
        if (cp <= 0) continue;
        const int n = MultiByteToWideChar(cp, 0, raw.data(), (int)raw.size(), nullptr, 0);
        if (n <= 0) continue;
        std::wstring w((size_t)n, L'\0');
        MultiByteToWideChar(cp, 0, raw.data(), (int)raw.size(), &w[0], n);
        return wideToUtf8(w);
    }
#endif
    // 兜底：合法序列照抄，非法字节逐个换成 U+FFFD。
    std::string out;
    out.reserve(raw.size());
    const unsigned char* p = (const unsigned char*)raw.data();
    size_t n = raw.size();
    for (size_t i = 0; i < n;) {
        const int len = utf8SeqLen(p[i]);
        if (len > 0 && i + (size_t)len <= n) {
            out.append((const char*)(p + i), (size_t)len);
            i += (size_t)len;
        } else {
            out += "\xEF\xBF\xBD";
            ++i;
        }
    }
    return out;
}

std::string bytesToUtf8Stream(std::string* pending, const std::string& chunk) {
    if (!pending) return bytesToUtf8(chunk);
    std::string buf;
    buf.swap(*pending);
    buf += chunk;
    const size_t tail = pendingTail(buf);
    const size_t usable = buf.size() - tail;
    pending->assign(buf, usable, tail);
    return bytesToUtf8(std::string_view(buf.data(), usable));
}

std::string utf8Truncate(const std::string& s, std::size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    std::size_t n = maxBytes;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

std::string utf8Tail(const std::string& s, std::size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    std::size_t start = s.size() - maxBytes;
    // 往后跳过续接字节（0b10xxxxxx），让切点落在字符起始处。
    while (start < s.size() && ((unsigned char)s[start] & 0xC0) == 0x80) ++start;
    return s.substr(start);
}

std::string utf8Slice(const std::string& s, std::size_t offset, std::size_t length) {
    if (offset >= s.size() || length == 0) return std::string();
    // 起点：往后跳过续接字节，让切点落在字符起始处（否则会带上半个字符的前缀字节）。
    std::size_t start = offset;
    while (start < s.size() && ((unsigned char)s[start] & 0xC0) == 0x80) ++start;
    // 终点：回退到字符边界（末尾的续接字节属于下一个字符，不算本次内容）。
    std::size_t end = start + length;
    if (end > s.size()) end = s.size();
    while (end > start && ((unsigned char)s[end] & 0xC0) == 0x80) --end;
    return s.substr(start, end - start);
}

LineSlice sliceByLines(const std::string& s, std::size_t offset, std::size_t limit,
                       std::size_t tolBytes) {
    LineSlice r;
    if (limit == 0 || s.empty()) return r;
    const std::size_t start = offset < s.size() ? offset : s.size();
    if (start >= s.size()) return r;
    std::size_t end = start + limit;
    if (end >= s.size()) {
        // 剩余内容不足一个窗口 ⇒ 一次读完（仍按整行结束）。
        r.whole_line = true;
        end = s.size();
    } else {
        // 窗口末端所在那一行的行尾（行尾 = 下一个换行符；没有换行符 = 全文末尾）。
        const std::size_t nl = s.find('\n', end);
        const std::size_t line_end = (nl == std::string::npos) ? s.size() : nl;
        if (line_end - start > (std::size_t)limit + tolBytes) {
            // 补齐整行超容差 ⇒ 退回按字节硬截断（切点落在 UTF-8 字符边界上）。
            end = start + limit;
            r.whole_line = false;
        } else {
            end = line_end;
            r.whole_line = true;
        }
    }
    r.text = utf8Slice(s, start, end - start);
    r.start = start;
    r.end = start + r.text.size();
    // 下一段的真实起点：整行读完 ⇒ 跨过换行符；硬截断 ⇒ 就是截断位置（不回退，否则会重读同一行）。
    r.next = (r.whole_line && r.end < s.size() && s[r.end] == '\n') ? r.end + 1 : r.end;
    return r;
}

std::string utf16BomToUtf8(std::string_view raw) {
    if (raw.size() < 2) return std::string(raw);
    const unsigned char b0 = (unsigned char)raw[0];
    const unsigned char b1 = (unsigned char)raw[1];
    const bool little = (b0 == 0xFF && b1 == 0xFE);
    const bool big = (b0 == 0xFE && b1 == 0xFF);
    if (!little && !big) return std::string(raw);
    const std::string_view body = raw.substr(2);
    std::string out;
    out.reserve(body.size());
    auto appendCp = [&](uint32_t cp) {
        if (cp < 0x80) {
            out.push_back((char)cp);
        } else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    };
    for (std::size_t i = 0; i + 1 < body.size(); i += 2) {
        const unsigned char c0 = (unsigned char)body[i];
        const unsigned char c1 = (unsigned char)body[i + 1];
        const uint32_t u = little ? ((uint32_t)c1 << 8 | c0) : ((uint32_t)c0 << 8 | c1);
        // 高代理 + 低代理 ⇒ 合成一个码点；落单的代理 ⇒ U+FFFD。
        if (u >= 0xD800 && u <= 0xDBFF && i + 3 < body.size()) {
            const unsigned char d0 = (unsigned char)body[i + 2];
            const unsigned char d1 = (unsigned char)body[i + 3];
            const uint32_t lo = little ? ((uint32_t)d1 << 8 | d0) : ((uint32_t)d0 << 8 | d1);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                appendCp(0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
                i += 2;
                continue;
            }
        }
        if (u >= 0xD800 && u <= 0xDFFF) {
            appendCp(0xFFFD);
            continue;
        }
        appendCp(u);
    }
    return out;
}

std::string trim(std::string s) {
    auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    std::size_t b = 0;
    while (b < s.size() && isSpace((unsigned char)s[b])) ++b;
    std::size_t e = s.size();
    while (e > b && isSpace((unsigned char)s[e - 1])) --e;
    return s.substr(b, e - b);
}

// 一个 UTF-8 字符的字节长度（首字节判定）；非法/越界一律按 1 字节算（不崩、不漏计）。
std::size_t utf8SeqLen(unsigned char c, std::size_t remain) {
    std::size_t len = 1;
    if ((c & 0x80) == 0x00) len = 1;
    else if ((c & 0xE0) == 0xC0) len = 2;
    else if ((c & 0xF0) == 0xE0) len = 3;
    else if ((c & 0xF8) == 0xF0) len = 4;
    if (len > remain) len = 1;
    return len;
}

std::size_t utf8CharCount(std::string_view s) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t len = utf8SeqLen((unsigned char)s[i], s.size() - i);
        ++n;
        i += len;
    }
    return n;
}

std::size_t utf8NonSpaceCharCount(std::string_view s) {
    auto isSpace = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t len = utf8SeqLen((unsigned char)s[i], s.size() - i);
        if (!isSpace((unsigned char)s[i])) ++n;
        i += len;
    }
    return n;
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::string toLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string nowIso8601() {
#ifdef _WIN32
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
#else
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm);
    return buf;
#endif
}

double estimateTokensFromChars(const std::string& s) {
    // 🔴 按**字符**计（不是字节）：一个汉字 ≈ 1 token，ASCII 4 字符 ≈ 1 token。
    //    旧实现按字节计（≥0x80 记 1.0）⇒ 一个汉字算 3 token ⇒ 偏大 3.5 倍。
    double toks = 0;
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            toks += 0.25;
            ++i;
            continue;
        }
        // 非 ASCII 首字节：按 UTF-8 序列长度跳过整个字符（连续字节 0x80~0xBF 不单独计）。
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        toks += 1.0;
        i += len;
    }
    return toks;
}

namespace {

// 文本 → 行数组(按 '\n' 切;末尾的空行不计)。
std::vector<std::string_view> splitLines(std::string_view s) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (start < s.size()) {
        const std::size_t nl = s.find('\n', start);
        if (nl == std::string_view::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, nl - start));
        start = nl + 1;
    }
    return out;
}

}  // namespace

LineDiff diffLines(std::string_view before, std::string_view after) {
    LineDiff d;
    const auto a = splitLines(before);
    const auto b = splitLines(after);
    const std::size_t n = a.size(), m = b.size();
    if (n == 0 && m == 0) return d;
    // DP 表上限 100 万格(约 2MB);超了退化为净行数(不做 LCS,避免 OOM)。
    constexpr std::size_t kMaxCells = 1000000;
    if (n == 0 || m == 0 || n * m > kMaxCells) {
        if (m >= n) d.added = (int)(m - n);
        else        d.removed = (int)(n - m);
        return d;
    }
    // LCS 动态规划:dp[i*(m+1)+j] = a 前 i 行与 b 前 j 行的最长公共子序列长度。
    // 公共子序列长度 <= min(n,m) <= sqrt(100万) = 1000 ⇒ uint16_t 足够。
    const std::size_t w = m + 1;
    std::vector<uint16_t> dp((n + 1) * w, 0);
    for (std::size_t i = 1; i <= n; ++i) {
        uint16_t* row = &dp[i * w];
        const uint16_t* prev = &dp[(i - 1) * w];
        for (std::size_t j = 1; j <= m; ++j) {
            row[j] = (a[i - 1] == b[j - 1]) ? (uint16_t)(prev[j - 1] + 1)
                                            : (uint16_t)std::max(prev[j], row[j - 1]);
        }
    }
    std::size_t i = n, j = m, lcs = 0;
    while (i > 0 && j > 0) {
        if (a[i - 1] == b[j - 1]) { ++lcs; --i; --j; }
        else if (dp[(i - 1) * w + j] >= dp[i * w + j - 1]) --i;
        else --j;
    }
    d.added = (int)(m - lcs);
    d.removed = (int)(n - lcs);
    return d;
}

// LCS DP 表的格数上限（与 diffLines 同口径）：行数乘积超它就不做逐行对齐（避免 OOM）。
constexpr std::size_t kMaxDiffCells = 1000000;
// 逐行操作的总数上限：两侧行数之和超它就不做逐行对齐（避免输出爆炸）。
constexpr std::size_t kMaxDiffLinesTotal = 40000;

std::vector<LineOp> diffLineOps(std::string_view before, std::string_view after) {
    std::vector<LineOp> ops;
    const auto a = splitLines(before);
    const auto b = splitLines(after);
    const std::size_t n = a.size(), m = b.size();
    if (n == 0 && m == 0) return ops;
    // 两侧行数之和超上限 ⇒ 不做逐行对齐(调用方退回「只报增删行数」,不编造逐行块)。
    if (n + m > kMaxDiffLinesTotal || n * m > kMaxDiffCells) return ops;
    // 一侧为空(新建文件 / 整文件删除)时 DP 循环自然不跑,下面的尾循环负责全部行。

    const std::size_t w = m + 1;
    std::vector<uint16_t> dp((n + 1) * w, 0);
    for (std::size_t i = 1; i <= n; ++i) {
        uint16_t* row = &dp[i * w];
        const uint16_t* prev = &dp[(i - 1) * w];
        for (std::size_t j = 1; j <= m; ++j) {
            row[j] = (a[i - 1] == b[j - 1]) ? (uint16_t)(prev[j - 1] + 1)
                                            : (uint16_t)std::max(prev[j], row[j - 1]);
        }
    }
    // 回溯出编辑序列（先倒着收集，最后整体反转）。
    // 平局时**优先 --j（新增）**：这样正向读出来的顺序是「先删后增」（unified diff 惯例），
    // 而不是「先增后删」。反向走时先撤掉新增、再撤掉删除，正序即得 -B / +C。
    ops.reserve(n + m);
    std::size_t i = n, j = m;
    while (i > 0 && j > 0) {
        if (a[i - 1] == b[j - 1]) {
            ops.push_back(LineOp{' ', (int)i, (int)j, std::string(a[i - 1])});
            --i; --j;
        } else if (dp[(i - 1) * w + j] > dp[i * w + j - 1]) {
            ops.push_back(LineOp{'-', (int)i, 0, std::string(a[i - 1])});
            --i;
        } else {
            ops.push_back(LineOp{'+', 0, (int)j, std::string(b[j - 1])});
            --j;
        }
    }
    while (i > 0) { ops.push_back(LineOp{'-', (int)i, 0, std::string(a[i - 1])}); --i; }
    while (j > 0) { ops.push_back(LineOp{'+', 0, (int)j, std::string(b[j - 1])}); --j; }
    std::reverse(ops.begin(), ops.end());
    return ops;
}

std::vector<LineHunk> groupLineHunks(const std::vector<LineOp>& ops, int context) {
    std::vector<LineHunk> hunks;
    if (ops.empty() || context < 0) context = 0;
    // 改动行在 ops 里的下标（不含上下文行）。
    std::vector<std::size_t> changed;
    for (std::size_t k = 0; k < ops.size(); ++k) {
        if (ops[k].kind != ' ') changed.push_back(k);
    }
    if (changed.empty()) return hunks;

    std::size_t idx = 0;
    while (idx < changed.size()) {
        // 本块覆盖 [start, end] 的改动行；两段改动相隔 <= 2*context 行则合并成一块。
        std::size_t first = changed[idx];
        std::size_t last = changed[idx];
        std::size_t next = idx + 1;
        while (next < changed.size() &&
               changed[next] - last <= (std::size_t)(2 * context + 1)) {
            last = changed[next];
            ++next;
        }
        const std::size_t lo = (first > (std::size_t)context) ? first - (std::size_t)context : 0;
        const std::size_t hi = std::min(ops.size() - 1, last + (std::size_t)context);
        LineHunk h;
        for (std::size_t k = lo; k <= hi; ++k) {
            h.lines.push_back(ops[k]);
            if (ops[k].old_line > 0 && h.old_start == 0) h.old_start = ops[k].old_line;
            if (ops[k].new_line > 0 && h.new_start == 0) h.new_start = ops[k].new_line;
        }
        hunks.push_back(std::move(h));
        idx = next;
    }
    return hunks;
}

}  // namespace memoc::util
