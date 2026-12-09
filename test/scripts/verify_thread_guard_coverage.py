#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_thread_guard_coverage.py —— 静态契约闸门：后台线程创建点必须受防崩护栏保护。

为什么需要它（真实事故，2026-11-01 02:53）：
    memoc.exe 崩了。dump 调用栈 = Session::runTask → Core::runTask → terminate → abort
    ⇒ 后台线程里逃出去的异常 ⇒ std::terminate ⇒ **整个进程 abort**（不是单次任务失败）。
    事后排查发现：当时只有「子 Agent spawn 线程」加了 try/catch，
    而**主 run 线程 / 会话巡检线程 / 并行恢复线程 / exec 线程 / 下载线程 / 子进程抽管线程**
    全都没有 ⇒ 任何一个抛异常都会带崩整个应用。

现在所有线程入口统一走公共护栏 `memoc::util::thread_guard::run`
（src/utils/support/thread_guard.{h,cpp}）⇒ 异常一律不逃出线程。

本闸门验什么（读源码 + 正则匹配）：
    G1 护栏公共组件存在（头 + 实现 + 编进 memoc_util 静态库）
    G2 已知的线程创建点全部被护栏包住（逐个列在 EXPECTED 里）
    G3 全仓扫描：再出现「裸线程体」就报红（防止以后新增线程又漏保护）

三态：PASS(0) / FAIL(1)。
跑法：python test/scripts/verify_thread_guard_coverage.py
"""
import os
import re
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "src")

# ── 已知线程创建点：文件 → 必须出现的护栏调用标记 ────────────────────────────
# 口径：每个点都必须在**同一个文件**里出现 thread_guard::run（或经由已登记的转发函数）。
EXPECTED = {
    "agent/product/subagent/sub_agent_runner.cpp": [
        "thread_guard::run",          # 子 Agent spawn 线程 + 超时看门狗
    ],
    "midware/chat/chat_round_launcher.cpp": [
        "thread_guard::run",          # 主 run 线程（Windows CreateThread + POSIX）
    ],
    "midware/chat/session_status_watch.cpp": [
        "thread_guard::run",          # 会话状态巡检线程
    ],
    "midware/exec/exec_runner.cpp": [
        "thread_guard::run",          # 一次性执行线程 + 长驻读取线程
    ],
    "midware/exec/desktop_shell.cpp": [
        "thread_guard::run",          # 启动期保留策略清扫线程
    ],
    "midware/project/project_bridge_compress.cpp": [
        "thread_guard::run",          # 压缩实验后台线程
    ],
    "midware/project/project_bridge_async.cpp": [
        "thread_guard::run",          # 重读命令后台线程池的 worker
    ],
    "midware/http/http_events.cpp": [
        "thread_guard::run",          # accept 线程 + 连接处理线程
    ],
    "midware/http/http_events_ws.cpp": [
        "thread_guard::run",          # WS 写线程
    ],
    "midware/runtime/runtime_jobs.cpp": [
        "thread_guard::run",          # 运行时作业线程
    ],
    "midware/runtime/runtime_manager_install.cpp": [
        "thread_guard::run",          # 运行时安装线程
    ],
    "agent/infra/tool/builtin/proc/proc.cpp": [
        "thread_guard::run",          # 子进程后台抽管线程
    ],
    "agent/infra/tool/builtin/computer_use/sidecar_client.cpp": [
        "thread_guard::run",          # sidecar stderr 常驻排空线程
    ],
    "utils/process_win.cpp": [
        "thread_guard::run",          # 子进程监视线程（Windows）
    ],
    "utils/process_posix.cpp": [
        "thread_guard::run",          # 子进程监视线程（POSIX）
    ],
    "utils/download/manager/dl_manager.cpp": [
        "thread_guard::run",          # 下载泵线程
    ],
    "utils/download/core/dl_task.cpp": [
        "thread_guard::run",          # 下载任务线程 + 监视线程 + 分片线程
    ],
}

# ── 文件级判据：这个文件起线程了吗（宽松）────────────────────────────────────
# 只用于 G2（判断「清单项是否已过时」）⇒ 出现线程类型或创建 API 就算起线程。
FILE_THREADS = re.compile(
    r"(std::thread|std::jthread|CreateThread\s*\(|_beginthreadex\s*\(|pthread_create\s*\()",
    re.IGNORECASE)

# ── 全仓扫描用的「裸线程体」特征 ──────────────────────────────────────────────
# 匹配 std::thread(...) / CreateThread(...) 后面**直接**跟 lambda/函数体，
# 且其作用域内不含 thread_guard::run ⇒ 判红。
# 🔴 2026-11-03 补一种**间接构造**写法：`std::vector<std::thread> workers; workers.emplace_back([...])`
#    （老 agent_resume 的并行 worker 就是这么起的 ⇒ 原正则看不见它 ⇒ 盲区）。
#    🔴 2026-11-03 再补一种：`std::thread 名(...)`（先起变量再传参）也是起线程，原正则看不见。
THREAD_SPAWN = re.compile(
    r"(std::thread\s*(\w+\s*)?\(|CreateThread\s*\(|_beginthreadex\s*\(|"
    r"std::vector\s*<\s*std::thread\s*>)", re.IGNORECASE)

# 允许的例外：这些文件里的线程体本身已内联 try/catch（逐个列出来，避免误报）。
ALLOW_BARE = {
    # Session::runTaskAsync —— 已内联 try/catch（含 std::exception 与未知异常），
    # 且异常不逃出线程（catch 后只是记日志）。
    "agent/product/session/session.cpp",
    # BackgroundTeardown —— workerLoop 内每段业务都有 try/catch 兜住。
    "midware/_util/background_teardown.cpp",
}

# 这些文件的线程体是「转发到已登记函数」⇒ 文件级已用 EXPECTED 校验，扫描时跳过。
SCAN_SKIP = {
    "utils/process_win.cpp",
    "utils/process_posix.cpp",
}


def read(rel):
    p = os.path.join(SRC, rel.replace("/", os.sep))
    try:
        with open(p, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return None


def g2_pass(txt, markers):
    """G2 判定：文件里确实还起线程 ⇒ 必须命中护栏标记；不起线程 ⇒ 清单项已过时，不判红。

    🔴 口径（2026-11-03）：线程迁走后（文件不再起线程）不再判红，避免假红；
       新增线程点漏登记由 G3 全仓扫描兜底（裸线程体当场报红）。
    参数：txt = 文件内容（None = 读不到）；markers = 必须出现的护栏标记列表。
    返回：True = 通过。
    """
    if txt is None:
        return False
    if not FILE_THREADS.search(txt):
        return True
    return all(m in txt for m in markers)


def main():
    results = []
    # G1 公共组件存在 + 编进静态库
    guard_h = os.path.join(SRC, "utils", "support", "thread_guard.h")
    guard_cpp = os.path.join(SRC, "utils", "support", "thread_guard.cpp")
    cmake = os.path.join(ROOT, "cmake", "memoc_storage.cmake")
    cmake_txt = ""
    try:
        with open(cmake, "r", encoding="utf-8", errors="replace") as f:
            cmake_txt = f.read()
    except OSError:
        pass
    g1 = (os.path.exists(guard_h) and os.path.exists(guard_cpp)
          and "support/thread_guard.cpp" in cmake_txt)
    results.append(("G1 公共护栏组件存在且编进 memoc_util", g1,
                    "thread_guard.{h,cpp} 存在=%s；memoc_storage.cmake 收录=%s"
                    % (os.path.exists(guard_h) and os.path.exists(guard_cpp),
                       "support/thread_guard.cpp" in cmake_txt)))

    # G2 已知线程创建点逐个校验
    for rel in sorted(EXPECTED):
        txt = read(rel)
        if txt is None:
            results.append(("G2 %s 受护栏保护" % rel, False, "文件读不到"))
            continue
        passed = g2_pass(txt, EXPECTED[rel])
        if passed and not FILE_THREADS.search(txt):
            detail = "该文件已不再创建线程（清单项过时，不判红）"
        else:
            missing = [m for m in EXPECTED[rel] if m not in txt]
            detail = "命中 %s" % ("/".join(EXPECTED[rel]) if not missing
                                  else "缺 " + ",".join(missing))
        results.append(("G2 %s 受护栏保护" % rel, passed, detail))

    # G3 全仓扫描：裸线程体
    bad = []
    for dirpath, dirnames, filenames in os.walk(SRC):
        dirnames[:] = [d for d in dirnames
                       if d not in ("third_party", "build", "node_modules")]
        for fn in filenames:
            if not fn.endswith((".cpp", ".h", ".cc", ".hpp")):
                continue
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, SRC).replace(os.sep, "/")
            if rel in SCAN_SKIP or rel in ALLOW_BARE:
                continue
            try:
                with open(full, "r", encoding="utf-8", errors="replace") as f:
                    txt = f.read()
            except OSError:
                continue
            for m in THREAD_SPAWN.finditer(txt):
                window = txt[m.start():m.start() + 1400]
                if "thread_guard::run" in window:
                    continue
                # 允许：线程体转发到已登记的转发函数（该文件在 EXPECTED 里且已命中护栏）。
                if rel in EXPECTED and "thread_guard::run" in txt:
                    continue
                line = txt[:m.start()].count("\n") + 1
                bad.append("%s:%d" % (rel, line))
                break
    results.append(("G3 全仓无未受保护的线程创建点", not bad,
                    "扫描通过" if not bad else "疑似裸线程体：%s" % ", ".join(bad[:8])))

    failed = 0
    for name, passed, detail in results:
        if passed:
            print("[PASS] %s — %s" % (name, detail))
        else:
            failed += 1
            print("[FAIL] %s — %s" % (name, detail))
    total = len(results)
    print("===========")
    print("Total: %d/%d (%d%%)" % (total - failed, total,
                                  (total * 100 // total) if total else 0))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
