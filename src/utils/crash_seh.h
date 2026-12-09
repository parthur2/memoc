// crash_seh.h —— Windows 未处理结构化异常（访问冲突 / 堆破坏 / fail-fast）落盘。
// 头文件内联：主程序与自测 TU 各编一份同一实现，既不引符号冲突也便于真机验证。
#pragma once

#ifdef _WIN32

#include <windows.h>

namespace crash_seh {

inline LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter = nullptr;

// 崩溃时刻堆可能已经坏了 ⇒ 这条路径不碰 C++ 堆，只用裸 Win32 句柄 + 调用方的栈缓冲。
inline void appendRaw(const char* buf, int len) {
    HANDLE h = CreateFileW(L"memoc_crash.txt", FILE_APPEND_DATA, FILE_SHARE_READ,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(h, buf, (DWORD)len, &wrote, nullptr);
    WriteFile(h, "\r\n", 2, &wrote, nullptr);
    CloseHandle(h);
}

// 记下异常码 / 命中地址 / 两个异常参数，然后交棒给前一个过滤器（可能不存在）。
inline LONG WINAPI filter(EXCEPTION_POINTERS* ep) {
    static LONG fired = 0;
    if (InterlockedExchange(&fired, 1) == 0) {
        const EXCEPTION_RECORD* rec = (ep != nullptr) ? ep->ExceptionRecord : nullptr;
        const unsigned long code = (rec != nullptr) ? rec->ExceptionCode : 0ul;
        const unsigned long long addr = (rec != nullptr) ? (unsigned long long)rec->ExceptionAddress : 0ull;
        const unsigned long long a0 =
            (rec != nullptr && rec->NumberParameters > 0) ? (unsigned long long)rec->ExceptionInformation[0] : 0ull;
        const unsigned long long a1 =
            (rec != nullptr && rec->NumberParameters > 1) ? (unsigned long long)rec->ExceptionInformation[1] : 0ull;
        char buf[320] = {0};
        const int n = wsprintfA(buf, "[seh] code=0x%08lX addr=0x%016I64X info0=0x%I64X info1=0x%I64X",
                                code, addr, a0, a1);
        if (n > 0) appendRaw(buf, n);
    }
    return (g_prev_filter != nullptr) ? g_prev_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

// 装兜底并记住前一个过滤器：CEF 的 crashpad 可能排前面也可能排后面，两边都要交棒。
inline void install() {
    g_prev_filter = SetUnhandledExceptionFilter(&filter);
}

}  // namespace crash_seh

#endif