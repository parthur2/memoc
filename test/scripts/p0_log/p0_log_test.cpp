// p0_log_test.cpp —— P0 崩溃（midware::Log 的 vsprintf_s 溢出 ⇒ exit 0xC0000409）修复的验证
// 两部分：契约单测（formatBounded 6 条契约）+ A/B 崩溃对照（old=0xC0000409 / new=0）。
// 崩因链与用法见 test/index.md「p0_log/」行。
#include "midware/_util/log_format.h"   // ← 生产同源（src/ 在 include 路径上）

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <process.h>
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

// 调用生产内核的薄包装（把 varargs 传进去）
std::string fmtB(std::size_t maxBytes, const char* f, ...) {
    va_list a; va_start(a, f);
    std::string r = midware::detail::formatBounded(f, a, maxBytes);
    va_end(a);
    return r;
}

bool has(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }

// ---- 旧实现：逐字复刻 midware_util.cpp 修复前 Log 的核心 ----
void oldLogBody(const char* fmt, ...) {
    char buf[1024];
    va_list a; va_start(a, fmt);
    // 🔴 溢出 → invalid-parameter → 0xC0000409
    vsprintf_s(buf, sizeof(buf), fmt, a);
    va_end(a);
    volatile std::size_t n = std::strlen(buf); (void)n;
}

// ---- 新实现：与生产 midware::Log 同源调用 ----
void newLogBody(const char* fmt, ...) {
    // 与 midware_util.cpp 的常量一致
    constexpr std::size_t kLogMaxBytes = 4096;
    va_list a; va_start(a, fmt);
    std::string line = midware::detail::formatBounded(fmt, a, kLogMaxBytes);
    va_end(a);
    volatile std::size_t n = line.size(); (void)n;
}

// ============================ A. 契约单测 ============================
int contractTests() {
    g_log += "[A] log_format.h 契约\n";

    // 契约 1：maxBytes == 0 → 空串，且不做任何写
    check(fmtB(0, "%s", "abc").empty(), "maxBytes=0 ⇒ 空串");

    // 契约 2：放得下 ⇒ 原样（与 snprintf 语义一致，不含结尾 NUL）
    check(fmtB(4096, "agent[%s]: %s", "sid0", "hello") == "agent[sid0]: hello",
          "短行原样输出");

    // 契约 3：恰好放得下（need == maxBytes-1）⇒ 原样、无标注
    {
        const std::string s(4095, 'A');
        const std::string r = fmtB(4096, "%s", s.c_str());
        check(r.size() == 4095 && r == s && !has(r, "截断"), "need==maxBytes-1 ⇒ 无截断");
    }

    // 契约 4：超 1 字节 ⇒ 截到 maxBytes-1 + 标注 1 字节
    {
        const std::string s(4096, 'B');
        const std::string r = fmtB(4096, "%s", s.c_str());
        check(r.size() > 4095 && r.compare(0, 4095, s, 0, 4095) == 0 && has(r, "…<截断 1 字节>"),
              "need==maxBytes ⇒ 截断 1 字节并标注");
    }

    // 契约 5：真实量级（100KB 请求 prompt）⇒ 不崩、头部完整、标注省略字节数
    {
        const std::string s(100000, 'C');
        const std::string r = fmtB(4096, "agent[%s]: %s", "sid0", s.c_str());
        // 前缀 = "agent[sid0]: " + 4095-len(prefix) 个 'C'
        const std::string want_prefix = std::string("agent[sid0]: ") + std::string(4095 - 13, 'C');
        check(r.compare(0, 4095, want_prefix) == 0, "100KB 输入：头部 4095 字符完整");
        // need = 13 + 100000 = 100013；保留 4095 ⇒ 省略 95918
        check(has(r, "…<截断 95918 字节>"), "100KB 输入：标注被省略字节数 95918");
        check(r.find('\0') == std::string::npos, "结果字符串内无内嵌 NUL");
    }

    // 契约 6：混排标量参数
    check(fmtB(4096, "%d/%s/%lld", 42, "x", 7LL) == "42/x/7", "混排标量参数");

    return 0;
}

// ============================ B. A/B 崩溃对照 ============================
std::uint32_t runChild(const std::string& exe, const char* mode) {
    const intptr_t rc = _spawnl(_P_WAIT, exe.c_str(), exe.c_str(), mode,
                                static_cast<char*>(nullptr));
    // ⚠ _spawnl 返回 intptr_t，把 32 位退出码**符号扩展**了：0xC0000409 会看到 0xFFFFFFFFC0000409。
    //   判据必须取低 32 位，不能直接和 3221226505（64 位字面量）比。
    const std::uint32_t code = static_cast<std::uint32_t>(rc);
    char hex[16];
    std::snprintf(hex, sizeof(hex), "%08X", static_cast<unsigned>(code));
    std::printf("  child %-9s exit=0x%s\n", mode, hex);
    std::fflush(stdout);
    g_log += "  child " + std::string(mode) + " exit=0x" + hex + "\n";
    return code;
}

int drive(const std::string& exe) {
    g_log += "[B] 新旧实现 A/B（同一份 100KB 输入）\n";
    const std::uint32_t old_rc = runChild(exe, "--old-log");
    const std::uint32_t new_rc = runChild(exe, "--new-log");
    check(old_rc == 0xC0000409u, "旧实现 exit == 0xC0000409 —— 复现成立");
    check(new_rc == 0u,          "新实现 exit == 0 —— 崩溃消除");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = (argc > 1) ? argv[1] : std::string();

    // 子进程 mode：只做一件事后立即退出，退出码即结论
    if (mode == "--old-log") {
        const std::string big(100000, 'x');
        oldLogBody("agent[%s]: %s", "sid0", big.c_str());
        std::printf("old: survived (unexpected)\n");
        return 0;
    }
    if (mode == "--new-log") {
        const std::string big(100000, 'x');
        newLogBody("agent[%s]: %s", "sid0", big.c_str());
        std::printf("new: survived (no crash)\n");
        // 只有「跑到底」才是 0；崩溃时拿不到这个返回值
        return 0;
    }

    g_log += "p0_log_test\n";
    contractTests();
    if (mode == "drive") drive(argv[0]);

    g_log += "\nRESULT: pass=" + std::to_string(g_pass) + " fail=" + std::to_string(g_fail) + "\n";
    std::printf("RESULT: pass=%d fail=%d\n", g_pass, g_fail);
    std::ofstream of("p0_log_out.txt", std::ios::app);
    if (of) of << g_log << "\n";
    return g_fail == 0 ? 0 : 2;
}
