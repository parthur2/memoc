#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_render_process_crash_selftest.py —— 渲染进程崩溃闸门的判定逻辑自证（防闸门恒绿）。

闸门恒绿比没有闸门更危险：它会让人以为「渲染进程死了有人盯着、崩了能自己爬起来」。
本自证用**合成数据**喂给 `judge()`，逐条断言「该红的一定红」：
    1 正常日志（观测到 + 终止回调 + GONE）→ 四条全过
    2 没有终止回调            → C2 必红
    3 终止原因是正常退出那类   → C3 必红
    4 没有首见记录（看门狗没跑）→ C1 必红
    5 没有 GONE（看门狗瞎了）  → C4 必红
    6 空日志不得全绿
    7 水位日志刷屏            → C5 必红
    8 正常水位条数            → C5 必绿
    9 完整恢复链路（2 次自动恢复 + 熔断 + 标题提示）→ C6/C7/C8 全绿
   10 只自动恢复 1 次          → C6 必红（恢复次数不够）
   11 页面没真的回来          → C6 必红（只有日志、没有真的活）
   12 没有熔断日志            → C7 必红（第 3 次仍在自动重载 ⇒ 崩溃循环）
   13 自动恢复 3 次           → C7 必红（熔断阈值没生效）
   14 标题里没有提示          → C8 必红（用户看不见 ⇒ 等于没提示）

跑法：python test/scripts/verify_render_process_crash_selftest.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

from verify_render_process_crash import judge  # noqa: E402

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


def by_rule(results, prefix):
    for name, passed, detail in results:
        if name.startswith(prefix):
            return passed, detail
    return None, "(没有 %s 的判定)" % prefix


GOOD_LOG = "\n".join([
    "[rsp] renderer pid=1234 rss=120MB（首见）",
    "[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_OOM error_code=0 error=Out of memory",
    "[rsp] renderer pid=1234 GONE（渲染进程已死）lastRss=2864MB alive=15842s",
])
GOOD_TERM = ("[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_OOM "
             "error_code=0 error=Out of memory")

# 完整链路：崩 1 ⇒ 自动恢复；崩 2 ⇒ 自动恢复；崩 3 ⇒ 熔断（不再自动重载）。
FULL_LOG = "\n".join([
    "[rsp] renderer pid=1234 rss=120MB（首见）",
    "[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_WAS_KILLED error_code=1 error=x",
    "[rsp] 崩溃自动恢复：500ms 后重载主窗（窗口内第 1 次崩溃）",
    "[rsp] renderer pid=5678 rss=132MB（首见）",
    "[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_WAS_KILLED error_code=1 error=x",
    "[rsp] 崩溃自动恢复：500ms 后重载主窗（窗口内第 2 次崩溃）",
    "[rsp] renderer pid=9012 rss=140MB（首见）",
    "[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_WAS_KILLED error_code=1 error=x",
    "[rsp] 自动恢复已熔断（60 秒内崩溃 3 次）⇒ 不再自动重载，请手动按 F5",
])
FULL_TERM = ("[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_WAS_KILLED "
             "error_code=1 error=x")
FULL_TITLE = "memoc — demo[页面反复崩溃，已停止自动恢复，请按 F5 重试]"


def main():
    # 1 正常日志 ⇒ 四条全过
    r = judge(GOOD_LOG, 1, GOOD_TERM)
    p1, d1 = by_rule(r, "C1")
    p2, d2 = by_rule(r, "C2")
    p3, d3 = by_rule(r, "C3")
    p4, d4 = by_rule(r, "C4")
    check("用例1 正常日志 → 四条判定全过",
          all(x is True for x in (p1, p2, p3, p4)),
          "C1=%s C2=%s C3=%s C4=%s" % (p1, p2, p3, p4))

    # 2 没有终止回调 ⇒ C2 / C3 必红
    r = judge("[rsp] renderer pid=1234 rss=120MB（首见）", 1, "没有渲染进程终止回调")
    p2, d2 = by_rule(r, "C2")
    p3, d3 = by_rule(r, "C3")
    check("用例2 没有终止回调 → C2/C3 必红", p2 is False and p3 is False,
          "C2=%s C3=%s" % (p2, p3))

    # 3 终止原因不是「非正常退出」⇒ C3 必红
    term_ok = ("[rsp] renderer TERMINATED browser=1 status=TS_LAUNCH_FAILED "
               "error_code=1 error=x")
    r = judge(GOOD_LOG, 1, term_ok)
    p3, d3 = by_rule(r, "C3")
    check("用例3 终止原因正常退出类 → C3 必红", p3 is False, "C3=%s %s" % (p3, d3))

    # 4 看门狗没跑（没有首见记录）⇒ C1 必红
    r = judge("[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_OOM", 1, GOOD_TERM)
    p1, d1 = by_rule(r, "C1")
    check("用例4 看门狗没跑 ⇒ C1 必红", p1 is False, "C1=%s %s" % (p1, d1))

    # 5 没有 GONE ⇒ C4 必红
    no_gone = "\n".join([
        "[rsp] renderer pid=1234 rss=120MB（首见）",
        "[rsp] renderer TERMINATED browser=1 status=TS_PROCESS_OOM error_code=0 error=x",
    ])
    r = judge(no_gone, 1, GOOD_TERM)
    p4, d4 = by_rule(r, "C4")
    check("用例5 没有 GONE ⇒ C4 必红", p4 is False, "C4=%s %s" % (p4, d4))

    # 6 空日志不得全绿
    r = judge("", 0, "没有渲染进程终止回调")
    reds = [x for x in r if x[1] is False]
    check("用例6 空日志不得误判为通过（至少一条红）", len(reds) >= 1,
          "判定 %d 条，红 %d 条" % (len(r), len(reds)))

    # 7 水位日志刷屏 ⇒ C5 必红（曾踩：lastRssLogMs 只在首见初始化 ⇒ 每 2 秒一条）
    spam = "\n".join(["[rsp] renderer pid=1234 rss=36MB"] * 30)
    r = judge(spam, 1, GOOD_TERM)
    p5, d5 = by_rule(r, "C5")
    check("用例7 水位日志刷屏 ⇒ C5 必红", p5 is False, "C5=%s %s" % (p5, d5))

    # 8 正常水位条数 ⇒ C5 必绿
    ok_water = "\n".join(["[rsp] renderer pid=1234 rss=36MB"] * 2)
    r = judge(ok_water, 1, GOOD_TERM)
    p5, d5 = by_rule(r, "C5")
    check("用例8 正常水位条数 ⇒ C5 必绿", p5 is True, "C5=%s %s" % (p5, d5))

    # 9 完整恢复链路 ⇒ C6/C7/C8 全绿
    r = judge(FULL_LOG, 1, FULL_TERM, recovered=True,
              recover_detail="ready=complete children=12 骨架在", title=FULL_TITLE)
    p6, d6 = by_rule(r, "C6")
    p7, d7 = by_rule(r, "C7")
    p8, d8 = by_rule(r, "C8")
    check("用例9 完整恢复链路 → C6/C7/C8 全绿",
          all(x is True for x in (p6, p7, p8)),
          "C6=%s C7=%s C8=%s" % (p6, p7, p8))

    # 10 只自动恢复 1 次 ⇒ C6 必红
    one_recover = "\n".join([
        "[rsp] renderer pid=1234 rss=120MB（首见）",
        "[rsp] 崩溃自动恢复：500ms 后重载主窗（窗口内第 1 次崩溃）",
        "[rsp] 自动恢复已熔断（60 秒内崩溃 3 次）⇒ 不再自动重载，请手动按 F5",
    ])
    r = judge(one_recover, 1, FULL_TERM, recovered=True, title=FULL_TITLE)
    p6, d6 = by_rule(r, "C6")
    check("用例10 只自动恢复 1 次 → C6 必红", p6 is False, "C6=%s %s" % (p6, d6))

    # 11 页面没真的回来（只有日志）⇒ C6 必红
    r = judge(FULL_LOG, 1, FULL_TERM, recovered=False,
              recover_detail="页面没挂起来", title=FULL_TITLE)
    p6, d6 = by_rule(r, "C6")
    check("用例11 页面没真的回来 → C6 必红", p6 is False, "C6=%s %s" % (p6, d6))

    # 12 没有熔断日志 ⇒ C7 必红
    no_block = "\n".join([
        "[rsp] renderer pid=1234 rss=120MB（首见）",
        "[rsp] 崩溃自动恢复：500ms 后重载主窗（窗口内第 1 次崩溃）",
        "[rsp] 崩溃自动恢复：500ms 后重载主窗（窗口内第 2 次崩溃）",
    ])
    r = judge(no_block, 1, FULL_TERM, recovered=True, title=FULL_TITLE)
    p7, d7 = by_rule(r, "C7")
    check("用例12 没有熔断日志 → C7 必红", p7 is False, "C7=%s %s" % (p7, d7))

    # 13 自动恢复 3 次 ⇒ C7 必红（熔断阈值没生效 ⇒ 会变崩溃循环）
    three = no_block + "\n[rsp] 崩溃自动恢复：500ms 后重载主窗（窗口内第 3 次崩溃）"
    r = judge(three, 1, FULL_TERM, recovered=True, title=FULL_TITLE)
    p7, d7 = by_rule(r, "C7")
    check("用例13 自动恢复 3 次 → C7 必红", p7 is False, "C7=%s %s" % (p7, d7))

    # 14 标题里没有提示 ⇒ C8 必红
    r = judge(FULL_LOG, 1, FULL_TERM, recovered=True, title="memoc — demo")
    p8, d8 = by_rule(r, "C8")
    check("用例14 标题里没有提示 → C8 必红", p8 is False, "C8=%s %s" % (p8, d8))

    total = len(PASSED) + len(FAILED)
    pct = (len(PASSED) * 100 // total) if total else 0
    print("============")
    print("Total: %d/%d (%d%%)" % (len(PASSED), total, pct))
    if FAILED:
        for f in FAILED:
            print("  FAILED: %s" % f)
        return 1
    print("ALL PASS：崩溃闸门的判定逻辑对「没回调/原因不对/看门狗瞎了/没恢复/没熔断/没提示」都咬得住")
    return 0


if __name__ == "__main__":
    sys.exit(main())
