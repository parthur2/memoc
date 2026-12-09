// apps/agent_cli_env.cpp —— 简化版:仅保留 exeDir / utf8Args helper(新 arch only)
// Phase 11 改造:loadRuntimeConfigs / resolveLogsDir / toLogPath 等旧 dialog 配合的接口全删。
#include "agent_cli_internal.h"

#ifdef _WIN32
#include <windows.h>
#else
#include "../utils/platform/platform.h"
#endif

namespace agent_cli {
namespace {

#ifdef _WIN32
std::wstring u8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
#endif

}  // namespace

// agent_cli.exe 所在目录(UTF-8,不含文件名);agent/*.yaml 与 workspace 在它的 .memoc 下。
// 尾部分隔符会被去掉：调用方按「目录 + "/子路径"」拼接。
std::string exeDir() {
#ifdef _WIN32
    wchar_t buf[2048];
    DWORD n = GetModuleFileNameW(nullptr, buf, 2048);
    if (n == 0 || n >= 2048) return "";
    std::wstring w(buf, n);
    auto slash = w.find_last_of(L"\\/");
    if (slash != std::wstring::npos) w = w.substr(0, slash);
    int ulen = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return "";
    std::string u((size_t)ulen, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &u[0], ulen, nullptr, nullptr);
    return u;
#else
    std::string p = plat::ExeDir();
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    return p;
#endif
}

// Windows argv → UTF-8 规范化:避免 CJK 字符在某些 locale 下被 ANSI 转码导致乱码
std::vector<std::string> utf8Args(int argc, char** argv) {
    if (argc <= 0 || !argv) return {};
    std::vector<std::string> out;
    out.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        if (!argv[i]) { out.emplace_back(); continue; }
#ifdef _WIN32
        // Windows 端: argv 实际是本地 ANSI;用 CommandLineToArgvW 拿 wide 再转 UTF-8
        // 简化版:用 u8ToWide(W->U8 反向) — 但 argv 是 ANSI;直接用 MultiByteToWideChar(CP_ACP)
        int wlen = MultiByteToWideChar(CP_ACP, 0, argv[i], -1, nullptr, 0);
        if (wlen <= 0) { out.emplace_back(argv[i]); continue; }
        std::wstring w((size_t)wlen - 1, L'\0');
        MultiByteToWideChar(CP_ACP, 0, argv[i], -1, &w[0], wlen);
        int ulen = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        if (ulen <= 0) { out.emplace_back(argv[i]); continue; }
        std::string u((size_t)ulen, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &u[0], ulen, nullptr, nullptr);
        out.push_back(std::move(u));
#else
        out.emplace_back(argv[i]);
#endif
    }
    return out;
}

}  // namespace agent_cli
