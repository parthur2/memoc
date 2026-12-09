"""verify_crash_seh_selftest.py — 崩溃落盘闸门的判定逻辑自证（防恒绿）。

闸门本身只跑 exe 再看文本；判定写宽了，实现坏掉时它也照样报绿。
这里直接喂两个判定纯函数各种输入：函数级（正常/进程崩/缺断言项/无判定行/有失败项/空输出）
与真崩级（正好 0xC0000005 且有记录/没崩/别的退出码/崩了但没记录）全都要判对。
"""

import os
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from verify_crash_seh import judge, judge_live

GOOD = ("PASS  异常码\n"
        "PASS  命中地址\n"
        "PASS  异常参数\n"
        "PASS  交棒\n"
        "PASS  不重复刷盘\n"
        "== crash_seh_selftest: FAIL 0 ==\n")
AV = 0xC0000005
SEH_LINE = "[seh] code=0xC0000005 addr=0x00007FF800001234 info0=0x1 info1=0x0\n"


def main():
    unit_cases = [
        ("函数级：正常输出 ⇒ 通过", GOOD, 0, True),
        ("函数级：进程被崩掉 ⇒ 报红", GOOD, -1073741819, False),
        ("函数级：缺「异常参数」⇒ 报红", GOOD.replace("PASS  异常参数\n", ""), 0, False),
        ("函数级：缺「不重复刷盘」⇒ 报红", GOOD.replace("PASS  不重复刷盘\n", ""), 0, False),
        ("函数级：一条判定行都没有 ⇒ 报红", "hello\n", 0, False),
        ("函数级：有失败项 ⇒ 报红", GOOD.replace("FAIL 0", "FAIL 1"), 0, False),
        ("函数级：空输出 ⇒ 报红", "", 0, False),
    ]
    live_cases = [
        ("真崩级：正常以 0xC0000005 崩且落了盘 ⇒ 通过", AV, SEH_LINE, True),
        ("真崩级：以无符号形式报 0xC0000005 ⇒ 也通过", AV - 0x100000000, SEH_LINE, True),
        ("真崩级：根本没崩（exit=0）⇒ 报红", 0, SEH_LINE, False),
        ("真崩级：崩成别的码 ⇒ 报红", 0xC0000409, SEH_LINE, False),
        ("真崩级：崩了但盘上没记录 ⇒ 报红", AV, "", False),
        ("真崩级：盘上是别的异常码 ⇒ 报红", AV, SEH_LINE.replace("0xC0000005", "0xC0000374"), False),
    ]

    bad = 0
    for name, text, code, want_pass in unit_cases:
        why = judge(text, code)
        got_pass = why is None
        if got_pass == want_pass:
            print("PASS  %s" % name)
        else:
            print("FAIL  %s —— 期望 %s，实际 %s（%s）" % (
                name, "通过" if want_pass else "报红", "通过" if got_pass else "报红", why))
            bad += 1

    for name, code, written, want_pass in live_cases:
        why = judge_live(code, written)
        got_pass = why is None
        if got_pass == want_pass:
            print("PASS  %s" % name)
        else:
            print("FAIL  %s —— 期望 %s，实际 %s（%s）" % (
                name, "通过" if want_pass else "报红", "通过" if got_pass else "报红", why))
            bad += 1

    total = len(unit_cases) + len(live_cases)
    print("\n== verify_crash_seh_selftest: %d/%d ==" % (total - bad, total))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())