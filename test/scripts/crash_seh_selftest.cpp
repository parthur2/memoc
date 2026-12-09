// crash_seh_selftest.cpp —— 自测：未处理异常过滤器真把异常码/命中地址/参数写进 memoc_crash.txt。
// 两种模式：默认喂构造好的异常记录（函数级）；--live 真写 0 地址触发 AV（走真 SEH 分发）。
#include "../../src/utils/crash_seh.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace {

int g_fail = 0;

// 断言辅助：任一条不成立就记 FAIL 并打印期望值与实际值。
void check(bool ok, const char* what, const std::string& detail = std::string()) {
    if (ok) {
        std::printf("PASS  %s\n", what);
    } else {
        std::printf("FAIL  %s%s%s\n", what, detail.empty() ? "" : " | ", detail.c_str());
        ++g_fail;
    }
}

// 读回落盘文件全文；读不到返回空串（由断言判红，不在这里吞错）。
std::string readFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::string();
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// 造一份访问冲突形态的异常记录：码 + 命中地址 + 两个参数，与真崩溃时收到的一致。
EXCEPTION_POINTERS makeProbe(EXCEPTION_RECORD& rec) {
    rec = EXCEPTION_RECORD{};
    rec.ExceptionCode = 0xC0000005ul;
    rec.ExceptionAddress = (PVOID)(ULONG_PTR)0x0000000140123456ull;
    rec.NumberParameters = 2;
    rec.ExceptionInformation[0] = (ULONG_PTR)0xDEADBEEF;
    rec.ExceptionInformation[1] = (ULONG_PTR)0x1234;
    EXCEPTION_POINTERS eps = {};
    eps.ExceptionRecord = &rec;
    return eps;
}

// 真崩模式的外层过滤器：先让被测过滤器落盘，再直接终止进程（避免系统弹「应用程序错误」框）。
LONG WINAPI liveFilter(EXCEPTION_POINTERS* ep) {
    crash_seh::filter(ep);
    ::TerminateProcess(::GetCurrentProcess(), (UINT)0xC0000005ul);
    return EXCEPTION_CONTINUE_SEARCH;
}

// 函数级自测：喂构造记录，核对落盘内容与交棒行为，不真崩。
int unitRun() {
    ::DeleteFileW(L"memoc_crash.txt");
    crash_seh::install();

    EXCEPTION_RECORD rec = {};
    EXCEPTION_POINTERS eps = makeProbe(rec);
    check(crash_seh::filter(&eps) == EXCEPTION_CONTINUE_SEARCH, "没有前一个过滤器时交棒给系统");

    const std::string text = readFile("memoc_crash.txt");
    check(!text.empty(), "落盘文件非空", "文件为空或没生成");
    check(text.find("[seh] code=0xC0000005") != std::string::npos, "记下了异常码 0xC0000005", text);
    check(text.find("addr=0x0000000140123456") != std::string::npos, "记下了命中地址", text);
    check(text.find("info0=0xDEADBEEF") != std::string::npos, "记下了第 1 个异常参数", text);
    check(text.find("info1=0x1234") != std::string::npos, "记下了第 2 个异常参数", text);
    check(crash_seh::filter(&eps) == EXCEPTION_CONTINUE_SEARCH, "同一进程第二次仍能正常交棒");
    check(readFile("memoc_crash.txt") == text, "同一进程只写一条（不重复刷盘）");

    std::printf("\n== crash_seh_selftest: FAIL %d ==\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}

// 真崩模式：真写 0 地址 ⇒ 走系统 AV 分发 ⇒ 必须由被测过滤器落盘后才退出。
int liveRun() {
    ::DeleteFileW(L"memoc_crash.txt");
    crash_seh::install();
    ::SetUnhandledExceptionFilter(&liveFilter);
    volatile int* p = nullptr;
    *p = 1;
    std::printf("FAIL  写 0 地址没有触发异常\n");
    return 1;
}

}  // namespace

// 入口：--live 走真崩溃路径，其余走函数级核对。
int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--live") == 0) return liveRun();
    return unitRun();
}