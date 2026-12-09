#!/usr/bin/env python3
"""scan_cpp_rules_selftest.py —— C++ 规则闸门自身的回归测试（scan_cpp_rules.py 能不能抓到该抓的）。

为什么要有这个：本轮修了 scan_cpp_rules.py 的两个**「闸门恒绿」级**盲区 ——
  ① count_comment_lines 用 "".join 把整个注释块拼成一行 ⇒ 注释行数恒为 1
     ⇒ **R2（函数注释 ≤ 3 行）从来没被检出过**（478 个文件，R2 一直是 0）；
  ② comment_block_before 在注释块顶到文件开头时返回**倒置区间** ⇒ 同样是 R2 漏报。
闸门最大的风险不是报红，是恒绿 —— 判据写错 ⇒ 那类违规永远检不出 ⇒ 闸门看着在跑，实际是空的。

跑法：python test/scripts/scan_cpp_rules_selftest.py
退出码：0 = 全过；1 = 有形态漏报。
"""
import io
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.stdout.reconfigure(encoding="utf-8", errors="replace")

import scan_cpp_rules as S

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TMP = os.path.join(ROOT, "tmp", "_cpp_rules_selftest")

LONG_BODY = "".join("  int v%d = %d;\n" % (i, i) for i in range(55))

# 每项：(用例名, 源码, 期望命中的规则集合, 期望命中条数)
CASES = [
    # ---- R1 文件头 ----
    ("R1 文件头 4 行 → 必报（同时也是该函数的 R2）",
     "// a\n// b\n// c\n// d\nint f() { return 1; }\n", {"R1", "R2"}, 2),
    ("R1 文件头 3 行 → 不报",
     "// a\n// b\n// c\nint f() { return 1; }\n", set(), 0),
    ("R1 块注释形式 4 行 → 必报",
     "/*\n * a\n * b\n */\nint f() { return 1; }\n", {"R1"}, 1),

    # ---- R2 函数上方注释（★ 盲区①：join 写错 ⇒ 恒为 1 行 ⇒ 从来检不出）----
    ("R2 函数上方 4 行注释 → 必报",
     "int f() { return 1; }\n// a\n// b\n// c\n// d\nint g() { return 2; }\n", {"R2"}, 1),
    ("R2 函数上方 3 行注释 → 不报",
     "int f() { return 1; }\n// a\n// b\n// c\nint g() { return 2; }\n", set(), 0),
    ("R2 注释块顶到文件开头 → 必报（★ 盲区②：倒置区间）",
     "// a\n// b\n// c\n// d\nint g() { return 2; }\n", {"R1", "R2"}, 2),
    ("R2 注释块顶到文件开头且 3 行 → 不报",
     "// a\n// b\n// c\nint g() { return 2; }\n", set(), 0),
    ("R2 块注释形式的函数说明 5 行 → 必报",
     "/**\n * a\n * b\n * c\n * d\n */\nint g() { return 2; }\n", {"R1", "R2"}, 2),

    # ---- R3 函数体 > 50 行 ----
    ("R3 函数体 55 行 → 必报",
     "int big() {\n%s}\n" % LONG_BODY, {"R3"}, 1),
    ("R3 函数体 10 行 → 不报",
     "int small() {\n  int a = 1;\n  return a;\n}\n", set(), 0),

    # ---- R4 函数体内行内注释 ----
    ("R4 代码行尾挂 // → 必报",
     "int f() {\n  int a = 1;   // 说明\n  return a;\n}\n", {"R4"}, 1),
    ("R4 独立整行注释在函数体内 → 不报",
     "int f() {\n  // 说明\n  int a = 1;\n  return a;\n}\n", set(), 0),
    ("R4 字符串里的 // → 不报",
     "int f() {\n  const char* u = \"http://x/y\";\n  return 0;\n}\n", set(), 0),
    ("R4 块注释里的 // → 不报",
     "int f() {\n  int a = 1;   /* 见 // 旧注 */\n  return a;\n}\n", set(), 0),
    ("R4 同行两个块注释（接缝会冒出 //）→ 不报",
     "int f() {\n  int a = load(x, /*limit*/10, /*asc*/true);\n  return a;\n}\n", set(), 0),
    ("R4 闭合命名空间的 // 标记 → 不报",
     "namespace n {\nint f() { return 1; }\n} // namespace n\n", set(), 0),
    ("R4 预处理指令行 → 不误判成函数",
     "#pragma comment(lib, \"x.lib\")\n#define INVALID_SOCKET (-1)\n"
     "int f() { return 1; }\n", set(), 0),
    ("R4 #if 分支里的函数 → 两套实现都纳入检查",
     "#ifdef _WIN32\nint w() { return 1; }\n#else\nint p() { return 2; }\n#endif\n",
     set(), 0),
    # 同一函数里的**多处**行内注释都要报（闸门读数必须等于真实违规数）
    ("R4 同一函数多处行尾注释 → 都要报",
     "int f() {\n"
     "  int a = 1;  // c1\n"
     "  int b = 2;  // c2\n"
     "  return a + b;\n"
     "}\n", {"R4"}, 2),
]


def write(path, text):
    with io.open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def scan(path):
    """跑两个预处理分支变体，按 (规则, 行) 去重后返回命中集合。"""
    got = set()
    for pick in (0, 1):
        for rule, line, msg, key in S.scan_file(path, pick):
            got.add((rule, line))
    return got


def main():
    if os.path.isdir(TMP):
        shutil.rmtree(TMP, ignore_errors=True)
    os.makedirs(TMP, exist_ok=True)

    fails = []
    total = 0
    for idx, (label, body, expect_rules, expect_count) in enumerate(CASES):
        total += 1
        path = os.path.join(TMP, "case_%02d.cpp" % idx)
        write(path, body)
        try:
            got = scan(path)
        except Exception as exc:
            fails.append((label, "扫描抛异常: %s" % exc, expect_rules))
            continue
        got_rules = set(r for r, _ in got)
        if got_rules != expect_rules or len(got) != expect_count:
            fails.append((label,
                          "实际命中 %s x%d，期望 %s x%d" % (
                              ",".join(sorted(got_rules)) or "-", len(got),
                              ",".join(sorted(expect_rules)) or "-", expect_count),
                          expect_rules))
        else:
            print("  [PASS] %s" % label)

    shutil.rmtree(TMP, ignore_errors=True)
    print("=" * 60)
    print("Total: %d/%d (%.0f%%)" % (total - len(fails), total,
                                     100.0 * (total - len(fails)) / total))
    if fails:
        print("FAIL  存在形态漏报：")
        for label, got, expect in fails:
            print("  %s -> %s（期望 %s）" % (label, got, expect))
        return 1
    print("ALL PASS：R1/R2/R3/R4 检出无盲区")
    return 0


if __name__ == "__main__":
    sys.exit(main())
