#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_webui_boot_selftest.py —— 启动冒烟闸门的判定逻辑自证（防闸门恒绿）。

闸门恒绿比没有闸门更危险：它会让人以为「界面能起来」有人盯着。
本自证用**合成数据**喂给 `judge()`，逐条断言「该红的一定红」：
    1 正常挂载（children>0 / 骨架齐全 / 无异常）→ 四条全过
    2 白屏（#root 无子元素）            → R1 必红
    3 没有 #root（页面都没加载）        → R1 必红
    4 缺骨架节点                        → R2 必红
    5 有未捕获异常                      → R3 必红
    6 有 console.error                  → R4 必红
    7 空输入（探针没拿到）不得误判为通过 → 至少一条红

跑法：python test/scripts/verify_webui_boot_selftest.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

from verify_webui_boot import CONSOLE_MARKER, judge, judge_renderer  # noqa: E402

PASSED = []
FAILED = []


def check(name, cond, detail=""):
    if cond:
        PASSED.append(name)
        print("[PASS] %s" % name)
    else:
        FAILED.append(name)
        print("[FAIL] %s" % name)
        if detail:
            print("       %s" % detail)


def probe(children=3, skeleton=(".z-shell", ".z-appbar", ".z-rail", ".z-rail-foot"), has_root=True):
    return {
        "hasRoot": has_root,
        "rootChildren": children,
        "rootHtmlLen": children * 100,
        "skeleton": [{"sel": s, "present": True, "w": 100, "h": 40} for s in skeleton],
    }


def by_rule(results, prefix):
    for name, passed, detail in results:
        if name.startswith(prefix):
            return passed, detail
    return None, "(没有 %s 的判定)" % prefix


def main():
    # 1 正常挂载
    r = judge(probe(), [], [])
    p1, _ = by_rule(r, "R1")
    p2, _ = by_rule(r, "R2")
    p3, _ = by_rule(r, "R3")
    p4, _ = by_rule(r, "R4")
    check("用例1 正常挂载 → 四条判定全过",
          all(x is True for x in (p1, p2, p3, p4)),
          "R1=%s R2=%s R3=%s R4=%s" % (p1, p2, p3, p4))

    # 2 白屏
    r = judge(probe(children=0), [], [])
    p1, d1 = by_rule(r, "R1")
    check("用例2 白屏（#root 无子元素）→ R1 必红", p1 is False, "R1=%s %s" % (p1, d1))

    # 3 没有 #root
    r = judge(probe(has_root=False), [], [])
    p1, d1 = by_rule(r, "R1")
    check("用例3 没有 #root → R1 必红", p1 is False, "R1=%s %s" % (p1, d1))

    # 4 缺骨架（.z-rail-foot 不在页面里）
    p_missing = probe()
    p_missing["skeleton"] = [
        {"sel": ".z-shell", "present": True, "w": 100, "h": 40},
        {"sel": ".z-appbar", "present": True, "w": 100, "h": 40},
        {"sel": ".z-rail", "present": True, "w": 100, "h": 40},
        {"sel": ".z-rail-foot", "present": False, "w": 0, "h": 0},
    ]
    r = judge(p_missing, [], [])
    p2, d2 = by_rule(r, "R2")
    check("用例4 缺骨架节点 → R2 必红", p2 is False, "R2=%s %s" % (p2, d2))

    # 5 未捕获异常
    r = judge(probe(), ["TypeError: c is not a function at GM"], [])
    p3, d3 = by_rule(r, "R3")
    check("用例5 有未捕获异常 → R3 必红", p3 is False, "R3=%s %s" % (p3, d3))

    # 6 console.error
    r = judge(probe(), [], ["TypeError: c is not a function"])
    p4, d4 = by_rule(r, "R4")
    check("用例6 有 console.error → R4 必红", p4 is False, "R4=%s %s" % (p4, d4))

    # 7 空输入不得误判为通过
    r = judge(None, [], [])
    reds = [x for x in r if x[1] is False]
    check("用例7 空探针不得误判为通过（至少一条红）", len(reds) >= 1, "判定 %d 条，红 %d 条" % (len(r), len(reds)))

    # 8 渲染进程观测通道：正常日志 ⇒ R5/R6/R7 全过
    good_log = "\n".join([
        "[rsp] renderer pid=1234 rss=120MB（首见）",
        "[console] lvl=3 %s (index.html:1)" % CONSOLE_MARKER,
    ])
    r = judge_renderer(good_log)
    p5, d5 = by_rule(r, "R5")
    p6, d6 = by_rule(r, "R6")
    p7, d7 = by_rule(r, "R7")
    check("用例8 正常日志 → R5/R6/R7 全过",
          all(x is True for x in (p5, p6, p7)),
          "R5=%s R6=%s R7=%s" % (p5, p6, p7))

    # 9 渲染进程中途死了 ⇒ R5 必红
    dead_log = "[rsp] renderer pid=1234 rss=2864MB\n[rsp] renderer pid=1234 GONE（渲染进程已死）"
    r = judge_renderer(dead_log)
    p5, d5 = by_rule(r, "R5")
    check("用例9 渲染进程中途死 ⇒ R5 必红", p5 is False, "R5=%s %s" % (p5, d5))

    # 10 看门狗没跑（没有 [rsp] 行）⇒ R5 必红
    r = judge_renderer("[console] lvl=3 %s" % CONSOLE_MARKER)
    p5, d5 = by_rule(r, "R5")
    check("用例10 看门狗没跑 ⇒ R5 必红", p5 is False, "R5=%s %s" % (p5, d5))

    # 11 console 落盘通道断了 ⇒ R6 必红
    r = judge_renderer("[rsp] renderer pid=1 rss=10MB（首见）")
    p6, d6 = by_rule(r, "R6")
    check("用例11 落盘通道断 ⇒ R6 必红", p6 is False, "R6=%s %s" % (p6, d6))

    # 12 有 JS 未捕获异常落盘 ⇒ R7 必红
    r = judge_renderer("[rsp] renderer pid=1 rss=10MB\n[jserror] TypeError: x is not a function")
    p7, d7 = by_rule(r, "R7")
    check("用例12 有 [jserror] ⇒ R7 必红", p7 is False, "R7=%s %s" % (p7, d7))

    # 13 空日志不得全绿
    r = judge_renderer("")
    reds = [x for x in r if x[1] is False]
    check("用例13 空日志不得误判为通过（至少一条红）", len(reds) >= 1,
          "判定 %d 条，红 %d 条" % (len(r), len(reds)))

    total = len(PASSED) + len(FAILED)
    pct = (len(PASSED) * 100 // total) if total else 0
    print("============")
    print("Total: %d/%d (%d%%)" % (len(PASSED), total, pct))
    if FAILED:
        for f in FAILED:
            print("  FAILED: %s" % f)
        return 1
    print("ALL PASS：启动冒烟闸门的判定逻辑对白屏/异常/缺件都咬得住（不是恒绿闸门）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
