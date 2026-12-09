"""verify_upload_selftest.py — 上传闸门的判定逻辑自证（防恒绿）。

闸门本身只跑一个 exe 再看文本；判定写宽了，实现坏掉时它也照样报绿。
这里直接喂判定纯函数各种输出：正常、进程崩、缺断言项、无判定行、有失败项、空输出，全都要判对。
"""

import os
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from verify_upload import judge

GOOD = ("PASS  文本文件内容内联进正文\n"
        "PASS  标签本身被替换掉了\n"
        "PASS  图片进了 images 列表\n"
        "PASS  PNG 被认成图片\n"
        "PASS  data URI 的前缀带 png mime\n"
        "PASS  base64 能往返\n"
        "PASS  超大文本被截断到 10MB\n"
        "PASS  缺失文件如实报出\n"
        "== upload_selftest: FAIL 0 ==\n")


def main():
    cases = [
        ("正常输出 ⇒ 通过", GOOD, 0, True),
        ("进程异常退出 ⇒ 报红", GOOD, -1073741819, False),
        ("缺「base64 能往返」⇒ 报红", GOOD.replace("PASS  base64 能往返\n", ""), 0, False),
        ("缺「截断到 10MB」⇒ 报红", GOOD.replace("PASS  超大文本被截断到 10MB\n", ""), 0, False),
        ("一条判定行都没有 ⇒ 报红", "hello\n", 0, False),
        ("有失败项 ⇒ 报红", GOOD.replace("FAIL 0", "FAIL 1"), 0, False),
        ("空输出 ⇒ 报红", "", 0, False),
    ]
    bad = 0
    for name, text, code, want_pass in cases:
        why = judge(text, code)
        got_pass = why is None
        if got_pass == want_pass:
            print("PASS  %s" % name)
        else:
            print("FAIL  %s —— 期望 %s，实际 %s（%s）" % (
                name, "通过" if want_pass else "报红", "通过" if got_pass else "报红", why))
            bad += 1
    print("\n== verify_upload_selftest: %d/%d ==" % (len(cases) - bad, len(cases)))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())