#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_thread_guard_coverage_selftest.py —— 线程护栏闸门自身的红绿对照自测。

为什么要有它（2026-11-03）：
    agent_resume 语义改写后 sub_agent_tools.cpp 不再自己起线程 ⇒ 闸门里那一项「过时」
    却仍判红。修的时候顺手发现闸门自己有个盲区：G3 的正则只认 `std::thread(` 这种
    **直接构造**写法，认不出 `std::vector<std::thread> workers; workers.emplace_back([...])`
    这种**间接构造**写法 —— 老 agent_resume 的并行 worker 当年就是这么起的（等于没被 G3 看见）。
    闸门放宽/收紧都容易「改完一直绿」，所以必须有自测把三种情形钉死。

🔴 自测**不许复制一份判定逻辑**（复制 ⇒ 自证假绿）⇒ 直接调用被测闸门导出的 g2_pass()。

三态：PASS(0) / FAIL(1)。
跑法：python test/scripts/verify_thread_guard_coverage_selftest.py
"""
import importlib.util
import os
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

HERE = os.path.dirname(os.path.abspath(__file__))
GATE = os.path.join(HERE, "verify_thread_guard_coverage.py")

_spec = importlib.util.spec_from_file_location("thread_guard_gate", GATE)
tg = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(tg)

GUARD = "thread_guard::run"

# 合成源文件片段：①直接构造线程 ②间接构造线程(vector + emplace_back) ③不起线程。
DIRECT_THREAD = "void f(){ std::thread t([](){ work(); }); }\n"
VEC_THREAD = "void f(){ std::vector<std::thread> workers; workers.emplace_back([this]{ work(); }); }\n"
NO_THREAD = "void f(){ int x = 1; }\n"

CASES = [
    # (说明, 文件内容, 是否命中护栏标记, G2 期望通过)
    ("直接构造线程 + 有护栏 ⇒ 通过", DIRECT_THREAD + GUARD + "(c, [](){});\n", True),
    ("直接构造线程 + 没护栏 ⇒ 拦下", DIRECT_THREAD, False),
    ("间接构造线程(vector+emplace_back) + 有护栏 ⇒ 通过", VEC_THREAD + GUARD + "(c, [](){});\n", True),
    ("间接构造线程(vector+emplace_back) + 没护栏 ⇒ 拦下（老盲区）", VEC_THREAD, False),
    ("不起线程（清单项过时）⇒ 不判红", NO_THREAD, True),
]


def main():
    results = []
    for name, content, want_pass in CASES:
        got = tg.g2_pass(content, [GUARD])
        results.append((name, got == want_pass,
                        "期望 %s，实际 %s" % ("通过" if want_pass else "拦下",
                                              "通过" if got else "拦下")))
    # G3 的线程创建点特征必须同时认得两种写法（老盲区就是漏了第二种）。
    results.append(("G3 特征认得直接构造 std::thread(",
                    bool(tg.THREAD_SPAWN.search(DIRECT_THREAD)), ""))
    results.append(("G3 特征认得间接构造 std::vector<std::thread>",
                    bool(tg.THREAD_SPAWN.search(VEC_THREAD)), ""))
    results.append(("文件级判据认得间接构造写法",
                    bool(tg.FILE_THREADS.search(VEC_THREAD)), ""))
    results.append(("文件级判据不把不起线程的文件算成起线程",
                    not tg.FILE_THREADS.search(NO_THREAD), ""))

    failed = 0
    for name, passed, detail in results:
        if passed:
            print("[PASS] %s %s" % (name, detail))
        else:
            failed += 1
            print("[FAIL] %s %s" % (name, detail))
    print("===========")
    print("Total: %d/%d" % (len(results) - failed, len(results)))
    if failed:
        print("== 线程护栏闸门自测：FAIL ==")
        return 1
    print("== 线程护栏闸门自测：PASS ==")
    return 0


if __name__ == "__main__":
    sys.exit(main())
