// cf_test.cpp —— 反证实验：区分「sink 2000 截断层」与「Log 4096 后备层」谁在起作用
// 目的：回答「两层修复里哪一层真正救了 e2e」——sink 单层不够、Log 后备层必需。
// 判据与复现方式见 test/index.md「p0_log/」行。
#include "midware/log_format.h"   // 生产同源

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <process.h>
#include <string>

namespace {

// 逐字复刻 src/midware/planner_sink.cpp::truncateLogLine（kLogLineMaxChars=2000）
std::string truncateLogLine(const std::string& s) {
    constexpr std::size_t k = 2000;
    if (s.size() <= k) return s;
    return s.substr(0, k) + "…<已省略 " + std::to_string(s.size() - k) +
           " 字节（完整内容见 per-sid 日志）>";
}

// 逐字复刻修复前 src/midware/midware_util.cpp::Log 的核心
void oldLogBody(const char* fmt, ...) {
    char buf[1024];
    va_list a; va_start(a, fmt);
    // 🔴 溢出 → 0xC0000409
    vsprintf_s(buf, sizeof(buf), fmt, a);
    va_end(a);
    volatile std::size_t n = std::strlen(buf); (void)n;
}

// 修复后：与 midware::Log 同源调用（maxBytes=4096）
void newLogBody(const char* fmt, ...) {
    va_list a; va_start(a, fmt);
    std::string line = midware::detail::formatBounded(fmt, a, 4096);
    va_end(a);
    volatile std::size_t n = line.size(); (void)n;
}

int g_pass = 0, g_fail = 0;
std::string g_log;

void check(bool c, const std::string& w) {
    if (c) ++g_pass; else ++g_fail;
    g_log += std::string(c ? "  PASS  " : "  FAIL  ") + w + "\n";
    std::printf("%s  %s\n", c ? "PASS" : "FAIL", w.c_str());
    std::fflush(stdout);
}

std::uint32_t runChild(const std::string& exe, const char* mode) {
    const intptr_t rc = _spawnl(_P_WAIT, exe.c_str(), exe.c_str(), mode,
                                static_cast<char*>(nullptr));
    // 取低 32 位
    const std::uint32_t code = static_cast<std::uint32_t>(rc);
    char hex[16];
    std::snprintf(hex, sizeof(hex), "%08X", static_cast<unsigned>(code));
    std::printf("  child %-16s exit=0x%s\n", mode, hex);
    std::fflush(stdout);
    g_log += "  child " + std::string(mode) + " exit=0x" + hex + "\n";
    return code;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = (argc > 1) ? argv[1] : std::string();
    const std::string big(100000, 'x');

    if (mode == "--sink2000-old") { std::string t = truncateLogLine(big); std::printf("line_bytes=%zu\n", t.size() + 13); oldLogBody("agent[%s]: %s", "sid0", t.c_str()); std::printf("survived\n"); return 0; }
    if (mode == "--sink2000-new") { std::string t = truncateLogLine(big); newLogBody("agent[%s]: %s", "sid0", t.c_str()); std::printf("survived\n"); return 0; }
    if (mode == "--raw-old")      { oldLogBody("agent[%s]: %s", "sid0", big.c_str()); std::printf("survived\n"); return 0; }
    if (mode == "--raw-new")      { newLogBody("agent[%s]: %s", "sid0", big.c_str()); std::printf("survived\n"); return 0; }

    // drive：契约 + A/B（含 sink 路径）
    g_log += "cf_test —— 反证：sink 2000 截断层 vs Log 4096 后备层\n";
    {
        const std::string t = truncateLogLine(big);
        const std::size_t formed = t.size() + std::string("agent[sid0]: ").size();
        std::printf("sink2000 后 msg=%zu 字节；旧 Log 需容纳 ≈%zu 字节 (>1024 ⇒ 必崩)\n",
                    t.size(), formed);
        g_log += "sink2000 msg=" + std::to_string(t.size()) +
                 " ; old Log need≈" + std::to_string(formed) + "\n";
    }
    const std::uint32_t so = runChild(argv[0], "--sink2000-old");
    const std::uint32_t sn = runChild(argv[0], "--sink2000-new");
    const std::uint32_t ro = runChild(argv[0], "--raw-old");
    const std::uint32_t rn = runChild(argv[0], "--raw-new");

    check(so == 0xC0000409u, "sink2000 + 旧 Log  ⇒ 仍 0xC0000409（sink 单层不足以救）");
    check(sn == 0u,          "sink2000 + 新 Log  ⇒ 0（4096 后备层不触顶、不崩）");
    check(ro == 0xC0000409u, "raw100KB + 旧 Log ⇒ 0xC0000409");
    check(rn == 0u,          "raw100KB + 新 Log ⇒ 0");

    g_log += "\nRESULT pass=" + std::to_string(g_pass) + " fail=" + std::to_string(g_fail) + "\n";
    std::printf("RESULT: pass=%d fail=%d\n", g_pass, g_fail);
    std::ofstream of("cf_out.txt", std::ios::app);
    if (of) of << g_log << "\n";
    return g_fail == 0 ? 0 : 2;
}
