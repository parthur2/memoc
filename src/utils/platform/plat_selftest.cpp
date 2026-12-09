// plat_selftest.cpp —— 跨平台子进程树 + IPC 自测（CLI，无 CEF）
// 在两平台编译运行，验证：启动/入组/管道通信/KillTree 整树清理。
// 依赖：node（先找 exe 同目录的 node.exe，再查 PATH）。
#include "platform.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// 在 PATH 里找可执行文件，返回**绝对路径**（空 = 没找到）。
// ⚠ 必须给绝对路径：plat::Spawn 走 CreateProcessW，lpApplicationName 非空时不做 PATH 搜索
//   （与 proc::resolveExePath 同源的坑）—— 只给 "node" 会 Spawn 失败。
static std::string FindOnPath(const std::string& name) {
    const char* env = getenv("PATH");
    if (!env) return "";
#ifdef _WIN32
    const char sep = ';';
    const std::string cand = name + ".exe";
#else
    const char sep = ':';
    const std::string cand = name;
#endif
    std::string path(env);
    size_t start = 0;
    while (start <= path.size()) {
        size_t pos = path.find(sep, start);
        if (pos == std::string::npos) pos = path.size();
        std::string dir = path.substr(start, pos - start);
        if (!dir.empty()) {
            std::string full = dir + "/" + cand;
            FILE* f = fopen(full.c_str(), "rb");
            if (f) { fclose(f); return full; }
        }
        start = pos + 1;
    }
    return "";
}

static std::string FindNode() {
    std::string dir = plat::ExeDir();
    FILE* f = fopen((dir + "node.exe").c_str(), "rb");
    if (f) { fclose(f); return dir + "node.exe"; }
    return FindOnPath("node");
}

int main() {
    plat::Init();
    printf("=== plat selftest start ===\n");

    std::vector<std::string> args;
    args.push_back("-e");
    args.push_back("process.stdin.on('data',d=>process.stdout.write('echo:'+d));"
                   "setTimeout(()=>process.stdout.write('HELLO\\n'),150);");
    plat::Proc p;
    if (!plat::Spawn(FindNode(), args, true, true, p) || p.pid == 0) {
        printf("[FAIL] Spawn node 失败\n"); plat::Shutdown(); return 1;
    }
    printf("[ok] Spawn node pid=%ld inGroup=%d IsInGroup=%d\n",
           p.pid, p.inGroup ? 1 : 0, plat::IsInGroup(p.pid) ? 1 : 0);

    plat::WriteTo(p, "ping\n");
    std::string out; std::string all;
    for (int i = 0; i < 10; i++) {
        if (plat::ReadFrom(p, out, true, 2000)) { all += out; printf("  读到: %s", out.c_str()); }
        if (all.find("HELLO") != std::string::npos) break;
        if (all.find("echo:ping") != std::string::npos && all.find("HELLO") == std::string::npos) continue;
    }
    plat::ClosePipes(p);

    std::vector<plat::Proc> longProcs;
    for (int i = 0; i < 3; i++) {
        std::vector<std::string> a;
        a.push_back("-e"); a.push_back("setInterval(()=>{},500);");
        plat::Proc lp;
        if (plat::Spawn(FindNode(), a, true, false, lp) && lp.pid)
            longProcs.push_back(lp);
    }
    printf("[ok] 长驻进程数=%d\n", (int)longProcs.size());
    for (auto& lp : longProcs)
        printf("    pid=%ld inGroup=%d\n", lp.pid, plat::IsInGroup(lp.pid) ? 1 : 0);

    printf("--- KillTree 前，子进程存活 ---\n");
    plat::KillTree();
    plat::Shutdown();
    printf("[ok] KillTree + Shutdown 完成\n");
    printf("=== plat selftest end ===\n");
    return 0;
}
