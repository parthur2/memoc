#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_session_teardown.py —— 静态契约：per-session 状态必须有「销毁即回收」的路径。

为什么要有这条闸门：per-session 状态散在三层的**进程级表**里，各调用方只清自己知道的那层
⇒ 漏一层就是永久泄漏，而且只有翻代码才知道漏在哪层（会话表看着正常，内存只增不减）。
可机器判定的口径（不判风格，只判「有没有回收路径」）：

  T1 统一出口存在 —— `teardownSessionScopedState` 定义在 session_teardown.cpp
  T2 出口按层调用 —— 该函数体（含其调用的同文件 helper）必须命中每一层的回收函数
  T3 会话销毁路径必须走到出口 —— `destroySession` 与 `destroyByWindow` 都调它
  T4 各层回收函数真的删条目 —— 不许只清内容/只置零就返回
     （判据：剥掉注释后函数体内必须出现 `erase(`）

跑法：python test/scripts/verify_session_teardown.py
退出码：0 = 全过；1 = 有违规。
"""
import os
import re
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

TEARDOWN_H = os.path.join(ROOT, "src", "midware", "_util", "session_teardown.h")
TEARDOWN_CPP = os.path.join(ROOT, "src", "midware", "_util", "session_teardown.cpp")
REGISTRY_CPP = os.path.join(ROOT, "src", "midware", "config", "session_registry.cpp")
TRACKER_CPP = os.path.join(ROOT, "src", "agent", "product", "subagent", "sub_agent_tracker.cpp")
PUMP_CPP = os.path.join(ROOT, "src", "midware", "chat", "queue_pump.cpp")

# 每一层的回收函数：出口必须把这几层都覆盖到（新增一层 ⇒ 在这里加一行）。
LAYER_ERASERS = [
    ("agent 层 文件改动收集器", "eraseTracker"),
    ("midware 层 队列泵计数", "erasePumpState"),
]

FAILS = []


def read(path):
    """读源文件（UTF-8，容错）；不存在返回空串。"""
    if not os.path.exists(path):
        return ""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def strip_comments(text):
    """剥掉 // 与 /* */ 注释（保留字符串原样），用于「代码里真的调了」的判定。"""
    out = []
    i, n = 0, len(text)
    while i < n:
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j == -1 else j
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j == -1 else j + 2
            continue
        if text[i] in "\"'":
            q = text[i]
            out.append(text[i])
            i += 1
            while i < n:
                if text[i] == "\\":
                    out.append(text[i:i + 2])
                    i += 2
                    continue
                out.append(text[i])
                if text[i] == q:
                    i += 1
                    break
                i += 1
            continue
        out.append(text[i])
        i += 1
    return "".join(out)


def func_body(text, name):
    """取函数 name 的函数体（剥注释后按花括号配对）；找不到返回 None。"""
    code = strip_comments(text)
    m = re.search(r"\b%s\s*\([^;{]*\)\s*(?:const\s*)?\{" % re.escape(name), code)
    if not m:
        return None
    depth, start = 0, m.end() - 1
    for k in range(start, len(code)):
        if code[k] == "{":
            depth += 1
        elif code[k] == "}":
            depth -= 1
            if depth == 0:
                return code[start:k + 1]
    return None


def check(name, cond, detail=""):
    """记一条断言结果。"""
    if cond:
        print("PASS  %s %s" % (name, detail))
    else:
        print("FAIL  %s %s" % (name, detail))
        FAILS.append(name)


def main():
    print("=== 会话级状态回收契约（静态判定：销毁路径必须把各层的进程级表清干净）===")
    th = read(TEARDOWN_H)
    tc = read(TEARDOWN_CPP)
    reg = read(REGISTRY_CPP)

    check("T1 统一回收出口已声明且已实现",
          "teardownSessionScopedState" in strip_comments(th) and
          func_body(tc, "teardownSessionScopedState") is not None,
          "session_teardown.{h,cpp}")

    # 出口函数体 + 同文件 helper：不要求调用方把各层写在同一个函数里（拆 helper 是规范要求）。
    body = func_body(tc, "teardownSessionScopedState") or ""
    helpers = ""
    for hname in re.findall(r"\b(\w+)\s*\(", body):
        if hname == "teardownSessionScopedState":
            continue
        hb = func_body(tc, hname)
        if hb:
            helpers += hb
    reachable = body + helpers
    missing = [label for label, fn in LAYER_ERASERS if fn not in reachable]
    check("T2 出口按层调用各层回收函数", not missing,
          "已覆盖 %d/%d%s" % (len(LAYER_ERASERS) - len(missing), len(LAYER_ERASERS),
                            "" if not missing else "，缺： " + "、".join(missing)))

    destroy = func_body(reg, "destroySession") or ""
    by_window = func_body(reg, "destroyByWindow") or ""
    check("T3-a 单会话销毁走统一出口",
          "teardownSessionScopedState" in destroy, "SessionRegistry::destroySession")
    check("T3-b 按窗口批量销毁走统一出口",
          "teardownSessionScopedState" in by_window, "SessionRegistry::destroyByWindow")

    bad = []
    for label, fn in LAYER_ERASERS:
        src = TRACKER_CPP if fn == "eraseTracker" else PUMP_CPP
        b = func_body(read(src), fn)
        if b is None:
            bad.append("%s（%s）没找到函数体" % (fn, label))
        elif "erase(" not in b:
            bad.append("%s（%s）没真的删条目" % (fn, label))
    check("T4 各层回收函数真的删条目（不许只清内容）", not bad,
          "" if not bad else "；".join(bad))

    print("=" * 60)
    if FAILS:
        print("FAILED  %d 项不通过" % len(FAILS))
        return 1
    print("PASS  会话级状态回收契约 6/6")
    return 0


if __name__ == "__main__":
    sys.exit(main())
