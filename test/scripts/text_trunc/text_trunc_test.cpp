// text_trunc_test.cpp —— midware 文本截断内核（text_truncate.h）的逐字节契约测试。
// 被测对象：src/midware/_util/text_truncate.h（header-only、零依赖、全 inline）＋同族 log_format.h；C 段是调用点静态弱守卫。
// 三部分：A 契约单测（逐字节，含 UTF-8 边界核心条）/ B 同族内核不回归 / C 调用点静态钉子（⚠ 文本级弱守卫，仅作补充）。
#include "midware/_util/text_truncate.h"   // ← 生产同源（src/ 在 include 路径上）
#include "midware/_util/log_format.h"      // ← 生产同源（Log 的有界格式化内核）

// ---- 本测试的详细说明（被测 API / 为什么要单独测 / 用法）----
// 被测 API（src/midware/_util/text_truncate.h，namespace midware::detail）：
//   std::size_t utf8BoundaryFloor(const std::string& s, std::size_t n);
//   std::string truncateUtf8(const std::string& s, std::size_t maxBytes, const std::string& hint);
//   std::string truncateUtf8Tail(const std::string& s, std::size_t maxBytes, const std::string& tail);
// 为什么单独一个测：这是「日志出口（log_format.h）」与「事件通道出口（planner_sink.cpp）」
// 共用的 UTF-8 安全截断内核。核心危险在于「多字节字符被切两半 ⇒ cef_app.log / window.onCppEvent
// 收到非法 UTF-8」。本测试的 A5 条专门把 maxBytes 落在某个 3 字节中文字符**中间**，逐字节
// 证明截断确实回退到字符边界，而不是碰巧对齐。
// 用法（🔴 不走 scripts/build.ps1）：
//   python tmp/p1_build.py --src test/scripts/text_trunc --build-dir build/text_trunc_test
//       （--log-dir test/scripts/text_trunc/_logs --no-c-compiler --targets text_trunc_test）
//   ./build/text_trunc_test/Release/text_trunc_test.exe drive              契约 + 同族内核 + 调用点
//   ./build/text_trunc_test/Release/text_trunc_test.exe --check-call-sites 只跑弱守卫

#include <cstdarg>
#include <cstdio>
#include <cstddef>
#include <fstream>
#include <sstream>
#include <string>

namespace {

int g_pass = 0;
int g_fail = 0;
std::string g_log;

void check(bool cond, const std::string& what) {
    if (cond) { ++g_pass; g_log += "  PASS  " + what + "\n"; }
    else      { ++g_fail; g_log += "  FAIL  " + what + "\n"; }
    std::printf("%s  %s\n", cond ? "PASS" : "FAIL", what.c_str());
    std::fflush(stdout);
}

bool has(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }

// 期望标注：hint 非空 / 空两种形态（与契约逐字一致）
std::string wantOmit(std::size_t n, const std::string& hint) {
    std::string r = "…<已省略 " + std::to_string(n) + " 字节";
    if (!hint.empty()) r += "（" + hint + "）";
    r += ">";
    return r;
}

// 调用生产内核的薄包装（把 varargs 传进去，与 test/scripts/p0_log 同口径）
std::string fmtB(std::size_t maxBytes, const char* f, ...) {
    va_list a; va_start(a, f);
    std::string r = midware::detail::formatBounded(f, a, maxBytes);
    va_end(a);
    return r;
}
// A1/A2：短串原样返回、恰好放下不加标记
static void testContractShort() {
    {
        const std::string s = "你好";
        const std::string r = midware::detail::truncateUtf8(s, 400, "hint");
        check(r == s, "A1 短串 maxBytes=400 ⇒ 原样返回（含中文）");
        check(!has(r, "已省略"), "A1 短串结果不含『已省略』标记");
    }

    // A2：s.size() == maxBytes 恰好 ⇒ 原样返回（边界不外扩、不误加标记）
    {
        // 6 字节
        const std::string s = "你好";
        const std::string r = midware::detail::truncateUtf8(s, s.size(), "hint");
        check(r == s, "A2 s.size()==maxBytes ⇒ 原样返回");
        check(!has(r, "已省略"), "A2 恰好放下 ⇒ 无标记");
    }
}

// A3/A4：超 1 字节与 100KB 大串的头部+标注逐字节相等
static void testContractExact() {
    {
        const std::size_t maxBytes = 10;
        const std::string s(maxBytes + 1, 'A');
        const std::string r = midware::detail::truncateUtf8(s, maxBytes, "hint");
        const std::string want = s.substr(0, maxBytes) + wantOmit(1, "hint");
        check(r == want, "A3 size==maxBytes+1 ⇒ 头+『已省略 1 字节（hint）』逐字节相等");
    }

    // A4：100KB 全 'x' ⇒ 头部长度恰好 maxBytes、标注数字 == 100000 - maxBytes
    {
        const std::size_t maxBytes = 400;
        const std::string s(100000, 'x');
        const std::string r = midware::detail::truncateUtf8(s, maxBytes, "hint");
        const std::string want = s.substr(0, maxBytes) + wantOmit(100000 - maxBytes, "hint");
        check(r == want, "A4 100KB ⇒ 头 400 + 标注省略 99600 字节（逐字节相等）");
        check(r.compare(0, maxBytes, std::string(maxBytes, 'x')) == 0, "A4 头部恰好 400 字节全 'x'");
    }
}

// A5（核心）：maxBytes 落在 3 字节中文字符中间 ⇒ 必须回退到字符边界
static void testContractMidChar() {
    {
        std::string s;
        // 30 字节
        for (int i = 0; i < 10; ++i) s += "一";
        const std::size_t maxBytes = 7;
        // 自证「真的切在中间」：第 7 字节本身必须是续接字节，否则这条测试没意义
        const bool lands_mid = ((static_cast<unsigned char>(s[7]) & 0xC0) == 0x80);
        check(lands_mid, "A5 前提自证：s[7] 是 UTF-8 续接字节（否则 maxBytes=7 没切在中间）");

        const std::string r = midware::detail::truncateUtf8(s, maxBytes, "hint");
        const std::string head = r.substr(0, r.find("…"));
        check(head.size() == 6, "A5 头部回退到 6 字节（2 个完整「一」，不是 7）");
        check(head == "一一", "A5 头部逐字节 == 两个完整中文字符");
        check(r == head + wantOmit(s.size() - 6, "hint"),
              "A5 标注省略字节数 == s.size()-6 == 24（回退后口径）");
    }
}

// A6/A7：maxBytes=0 与 hint 为空串两种边界形态
static void testContractEdge() {
    {
        // 6 字节
        const std::string s = "你好";
        const std::string r = midware::detail::truncateUtf8(s, 0, "hint");
        check(r == wantOmit(6, "hint"), "A6 maxBytes=0 ⇒ 空头 + 『已省略 6 字节（hint）』");
        check(r.compare(0, 3, "…") == 0, "A6 结果以『…』开头（头部为空）");
    }

    // A7：hint 为空串 ⇒ 『…<已省略 N 字节>』，不得出现空括号
    {
        const std::size_t maxBytes = 400;
        const std::string s(100000, 'x');
        const std::string r = midware::detail::truncateUtf8(s, maxBytes, "");
        check(r == s.substr(0, maxBytes) + wantOmit(100000 - maxBytes, ""),
              "A7 hint 为空 ⇒ 『…<已省略 99600 字节>』逐字节相等");
        check(!has(r, "（）") && !has(r, "（"), "A7 无空括号『（）』");
    }
}

// A8：truncateUtf8Tail（头 + tail 形态，也守住 UTF-8 边界）
static void testContractTail() {
    {
        const std::string s = "你好";
        check(midware::detail::truncateUtf8Tail(s, 400, "...") == s,
              "A8a truncateUtf8Tail 短串原样");
        const std::size_t maxBytes = 400;
        const std::string big(100000, 'x');
        const std::string r = midware::detail::truncateUtf8Tail(big, maxBytes, "...");
        check(r == big.substr(0, maxBytes) + "...", "A8b 超限 ⇒ substr(0,400)+\"...\"");
        check(!has(r, "已省略"), "A8b tail 形态不含『已省略』标记");
        // UTF-8 边界：tail 形态同样要回退（s="一"*10, maxBytes=7 ⇒ 头 6 字节）
        std::string u;
        for (int i = 0; i < 10; ++i) u += "一";
        check(midware::detail::truncateUtf8Tail(u, 7, "!") == "一一!",
              "A8c tail 形态也守住 UTF-8 边界（6 字节 + tail）");
    }
}

// A9：utf8BoundaryFloor 的各种边界情形
static void testContractBoundaryFloor() {
    {
        const std::string ascii = "abc";
        check(midware::detail::utf8BoundaryFloor(ascii, 10) == 3, "A9a n>=size ⇒ size");
        check(midware::detail::utf8BoundaryFloor(ascii, 3) == 3, "A9b n==size（字符边界）⇒ 原样");

        std::string u;
        // E4 B8 80 循环
        for (int i = 0; i < 10; ++i) u += "一";
        check(midware::detail::utf8BoundaryFloor(u, 7) == 6, "A9c n=7 落在续接字节 ⇒ 回退到 6");
        check(midware::detail::utf8BoundaryFloor(u, 6) == 6, "A9d n=6 已是字符边界 ⇒ 原样");
        check(midware::detail::utf8BoundaryFloor(u, 0) == 0, "A9e n=0 ⇒ 0");

        // 61 E4 B8 80
        const std::string a1 = std::string("a") + "一";
        check(midware::detail::utf8BoundaryFloor(a1, 3) == 1,
              "A9f n=3 落在「一」的第 2 个字节 ⇒ 回退到 1（'a' 之后）");
        check(midware::detail::utf8BoundaryFloor(a1, 4) == 4, "A9g n=4 是尾边界 ⇒ 4");
    }
}

// A 段调度：逐字节契约（含 UTF-8 边界核心条）。
int contractTests() {
    g_log += "[A] text_truncate.h 契约（逐字节）\n";
    testContractShort();
    testContractExact();
    testContractMidChar();
    testContractEdge();
    testContractTail();
    testContractBoundaryFloor();
    return 0;
}

// ======================= B. log_format.h 同族内核不回归 =======================
// 目的：把「日志出口」与「事件通道出口」两个内核用同一批测试钉住。100KB 单行是历史
// 崩溃源（vsprintf_s 溢出 ⇒ 0xC0000409），必须证明新内核不崩且有界 + 带截断标记。
int logKernelTests() {
    g_log += "[B] log_format.h 同族内核（不回归）\n";
    // 与 midware_util.cpp 的常量一致
    constexpr std::size_t kLogMaxBytes = 4096;
    const std::string big(100000, 'x');
    const std::string r = fmtB(kLogMaxBytes, "%s", big.c_str());

    check(!r.empty(), "B1 100KB 单行不崩、结果非空");
    // ⚠️ 口径澄清：formatBounded 的 maxBytes 是「正文上限」。超限时它先截到 maxBytes-1，
    //    再**追加** "…<截断 N 字节>" 标注 ⇒ 返回串长度 = (maxBytes-1) + 标注字节数，
    //    实测 = 4095 + 24 = 4119 > 4096。故「≤ 4096」对**截断行**字面不成立；真正的不变量是
    //    「正文 ≤ maxBytes-1 且总长 ≤ maxBytes-1 + 标注余量」。e2e_p0.py 同样用 +256 余量。
    check(r.size() <= kLogMaxBytes + 256, "B2 结果有界（≤ 4096 + 标注余量 256）");
    check(r.compare(0, kLogMaxBytes - 1, std::string(kLogMaxBytes - 1, 'x')) == 0,
          "B3 正文头部恰好 4095 字节全 'x'");
    check(has(r, "…<截断"), "B4 含『…<截断』标记");
    check(r.find('\0') == std::string::npos, "B5 结果内无内嵌 NUL");
    g_log += "  (note) 实测截断行长度 = " + std::to_string(r.size()) +
             " 字节 = 4095 正文 + 标注；『≤4096』对正文成立、对截断行不成立。\n";
    std::printf("  (note) formatBounded(4096) 截断行实测长度 = %zu 字节\n", r.size());
    return 0;
}

// ======================= C. 调用点静态钉子（弱守卫） =======================
std::string readFileBytes(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss; ss << f.rdbuf();
    return ss.str();
}

bool fileExists(const std::string& p) { std::ifstream f(p, std::ios::binary); return f.good(); }

std::string normalizeSlashes(std::string s) {
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}

// 从 src 中 marker 之后的第一个 '{' 起做花括号配对，取出**整个函数体**文本。
// 返回 false = 没找到 marker / 没找到 '{' / 花括号不配对。
bool extractBody(const std::string& src, const std::string& marker, std::string& out) {
    const std::size_t p = src.find(marker);
    if (p == std::string::npos) return false;
    const std::size_t b = src.find('{', p);
    if (b == std::string::npos) return false;
    int depth = 0;
    for (std::size_t i = b; i < src.size(); ++i) {
        if (src[i] == '{') ++depth;
        else if (src[i] == '}') {
            if (--depth == 0) { out = src.substr(b, i - b + 1); return true; }
        }
    }
    return false;
}

// 由本文件路径（__FILE__）反推仓库根，再定位 planner_sink.cpp；找不到就退到硬编码。
// 二者都不存在时返回候选路径（callSiteTests 会因为读空而 FAIL，便于定位）。
std::string plannerSinkPath() {
    const std::string f = normalizeSlashes(__FILE__);
    const std::size_t p = f.rfind("test/scripts/");
    if (p != std::string::npos) {
        const std::string cand = f.substr(0, p) + "src/midware/planner_sink.cpp";
        if (fileExists(cand)) return cand;
    }
    const std::string fallback = "D:/ai/ai/memoc/src/midware/planner_sink.cpp";
    return fileExists(fallback) ? fallback : std::string("D:/ai/ai/memoc/src/midware/planner_sink.cpp");
}

int callSiteTests(const std::string& path) {
    g_log += "[C] 调用点静态钉子（⚠ 弱守卫）\n";
    const std::string src = readFileBytes(path);
    if (src.empty()) {
        check(false, "C0 读取 planner_sink.cpp（" + path + "）");
        return 0;
    }
    std::printf("[C] planner_sink.cpp = %s (%zu 字节)\n", path.c_str(), src.size());
    g_log += "  file = " + path + "\n";

    std::string body;
    check(extractBody(src, "PlannerSink::onLogLine", body) && has(body, "truncateLogLine("),
          "C1 onLogLine 函数体里出现 truncateLogLine(");
    check(extractBody(src, "PlannerSink::onResponseEvent", body) && has(body, "truncateLogLine("),
          "C2 onResponseEvent 函数体里出现 truncateLogLine(（诊断支路）");
    check(extractBody(src, "PlannerSink::onStepDone", body) && has(body, "truncateToolOutput("),
          "C3 onStepDone 函数体里出现 truncateToolOutput(");
    check(!has(src, "encodeLog(sid_, text)"),
          "C4 文件内不出现裸 encodeLog(sid_, text)（未截断形态）");

    g_log += "  ⚠ 弱守卫声明：本组是**文本级**匹配，不做 AST 解析。失效条件：函数/形参改名、"
             "把调用挪进新 helper、语句换行拆分、宏封装、常量折叠 —— 都会误报。"
             "它只做补充，不能替代 [A] 的逐字节断言。\n";
    std::printf("  (weak-guard) 见 _logs/输出：改名/重构会误报，仅作补充\n");
    return 0;
}

void emit() {
    g_log += "\nRESULT: pass=" + std::to_string(g_pass) + " fail=" + std::to_string(g_fail) + "\n";
    std::printf("RESULT: pass=%d fail=%d\n", g_pass, g_fail);
    std::ofstream of("text_trunc_out.txt", std::ios::app);
    if (of) of << g_log << "\n";
}

}  // namespace
int main(int argc, char** argv) {
    const std::string mode = (argc > 1) ? argv[1] : std::string();

    if (mode == "--check-call-sites") {
        g_log += "text_trunc_test (call-sites only)\n";
        const std::string path = (argc > 2) ? std::string(argv[2]) : plannerSinkPath();
        callSiteTests(path);
        emit();
        return g_fail == 0 ? 0 : 2;
    }

    g_log += "text_trunc_test\n";
    // [A] 逐字节契约（含 UTF-8 边界核心条）
    contractTests();
    // [B] 同族内核不回归
    logKernelTests();
    // drive = 全量（含弱守卫）
    if (mode == "drive") {
        callSiteTests(plannerSinkPath());
    }
    emit();
    return g_fail == 0 ? 0 : 2;
}