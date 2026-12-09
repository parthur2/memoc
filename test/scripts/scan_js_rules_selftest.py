#!/usr/bin/env python3
"""scan_js_rules_selftest.py —— 前端规则闸门自身的回归测试（scan_js_rules.py 能不能抓到该抓的）。

为什么要有这个：闸门最大的风险不是「报红」，是**恒绿** ——
判据写错 ⇒ 那种形态的违规永远检不出 ⇒ 闸门看着在跑，实际是空的。

本脚本覆盖本轮真实修掉的两个盲区（都是「闸门恒绿」级）：
  ① count_comment_lines 用 "".join 把整个注释块拼成一行 ⇒ 注释行数恒为 1
     ⇒ **R2 从来没被检出过**（478 个 C++ 文件 + 170 个前端文件，R2 一直是 0）；
  ② comment_block_before 在注释块顶到文件开头时返回**倒置区间** ⇒ 切片为空
     ⇒ 同样是 R2 漏报。

跑法：python test/scripts/scan_js_rules_selftest.py
退出码：0 = 全过；1 = 有形态漏报。
"""
import io
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.stdout.reconfigure(encoding="utf-8", errors="replace")

import scan_js_rules as J

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TMP = os.path.join(ROOT, "tmp", "_js_rules_selftest")

# 每项：(用例名, 源码, 期望命中的规则集合, 期望命中条数)
CASES = [
    # ---- R1 文件头 ----
    ("R1 文件头 4 行 → 必报", "// a\n// b\n// c\n// d\nconst x = 1;\n", {"R1"}, 1),
    ("R1 文件头 3 行 → 不报", "// a\n// b\n// c\nconst x = 1;\n", set(), 0),
    ("R1 文件头块里夹空行 → 按跨度计（与 C++ 侧同口径）",
     "// a\n// b\n\n// c\nconst x = 1;\n", {"R1"}, 1),
    ("R1 无文件头 → 不报", "const x = 1;\n", set(), 0),
    ("R1 块注释形式 4 行 → 必报",
     "/*\n * a\n * b\n */\nconst x = 1;\n", {"R1"}, 1),

    # ---- R2 函数上方注释（★ 盲区①：join 写错 ⇒ 恒为 1 行 ⇒ 从来检不出）----
    ("R2 函数上方 4 行注释 → 必报",
     "function f() {\n  return 1;\n}\n"
     "// a\n// b\n// c\n// d\nfunction g() {\n  return 2;\n}\n", {"R2"}, 1),
    ("R2 函数上方 3 行注释 → 不报",
     "function f() {\n  return 1;\n}\n"
     "// a\n// b\n// c\nfunction g() {\n  return 2;\n}\n", set(), 0),
    ("R2 注释块顶到文件开头 → 必报（★ 盲区②：倒置区间）",
     "// a\n// b\n// c\n// d\nfunction g() {\n  return 2;\n}\n", {"R1", "R2"}, 2),
    ("R2 注释块顶到文件开头且 3 行 → 不报",
     "// a\n// b\n// c\nfunction g() {\n  return 2;\n}\n", set(), 0),
    ("R2 注释块与函数之间隔空行 → 仍算函数上方注释",
     "function f() {\n  return 1;\n}\n"
     "// a\n// b\n// c\n// d\n\nfunction g() {\n  return 2;\n}\n", {"R2"}, 1),
    ("R2 箭头函数上方 4 行注释 → 必报",
     "// a\n// b\n// c\n// d\nconst g = () => {\n  return 2;\n};\n", {"R1", "R2"}, 2),
    ("R2 块注释形式的函数说明 5 行 → 必报",
     "/**\n * a\n * b\n * c\n * d\n */\nfunction g() {\n  return 2;\n}\n", {"R1", "R2"}, 2),
    ("R2 块注释形式的函数说明（不在文件头）→ 只报 R2",
     "const z = 1;\n\n/**\n * a\n * b\n * c\n * d\n */\nfunction g() {\n  return 2;\n}\n", {"R2"}, 1),

    # ---- R4 函数体内行尾注释 ----
    ("R4 代码行尾挂 // → 必报",
     "function f() {\n  const a = 1;   // 这是一句说明\n  return a;\n}\n", {"R4"}, 1),
    ("R4 独立整行注释在函数体内 → 不报",
     "function f() {\n  // 这是一句说明\n  const a = 1;\n  return a;\n}\n", set(), 0),
    ("R4 字符串里的 // → 不报",
     "function f() {\n  const a = 'http://x/y';\n  return a;\n}\n", set(), 0),
    ("R4 代码里的 URL → 不报",
     "function f() {\n  fetch('http://x/y');\n  return 1;\n}\n", set(), 0),
    ("R4 模板串里的 // → 不报",
     "function f() {\n  const a = `see http://x`;\n  return a;\n}\n", set(), 0),
    ("R4 正则里的 // → 不报",
     "function f() {\n  const re = /a\\/\\/b/;\n  return re;\n}\n", set(), 0),
    ("R4 代码行尾挂块注释 → 不报（与 C++ 侧同口径：只判 //）",
     "function f() {\n  const a = 1; /* 说明 */\n  return a;\n}\n", set(), 0),
    ("R4 同行两个块注释（接缝会冒出 //）→ 不报",
     "function f() {\n  const a = load(x, /*limit*/10, /*asc*/true);\n  return a;\n}\n", set(), 0),
    ("R4 函数体外的行尾注释 → 不报",
     "const a = 1;   // 模块级说明\nexport { a };\n", set(), 0),
    ("R4 嵌套函数体里的行尾注释 → 必报",
     "function f() {\n  function g() {\n    const a = 1;  // 说明\n    return a;\n  }\n  return g;\n}\n", {"R4"}, 1),
    ("R4 对象方法里的行尾注释 → 必报",
     "const o = {\n  run() {\n    const a = 1;   // 说明\n    return a;\n  },\n};\n", {"R4"}, 1),
    # 同一函数里的**多处**行内注释都要报（闸门读数必须等于真实违规数）
    ("R4 同一函数多处行尾注释 → 都要报",
     "function f() {\n"
     "  const a = 1  // c1\n"
     "  const b = 2  // c2\n"
     "  return a + b\n"
     "}\n", {"R4"}, 2),
]


def write(path, text):
    with io.open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def main():
    if os.path.isdir(TMP):
        shutil.rmtree(TMP, ignore_errors=True)
    os.makedirs(TMP, exist_ok=True)

    fails = []
    total = 0
    for idx, (label, body, expect_rules, expect_count) in enumerate(CASES):
        total += 1
        path = os.path.join(TMP, "case_%02d.js" % idx)
        write(path, body)
        try:
            issues = J.scan_file(path)
        except Exception as exc:
            fails.append((label, "扫描抛异常: %s" % exc, expect_rules, set()))
            continue
        got_rules = set(r for r, _, _ in issues)
        got_count = len(issues)
        if got_rules != expect_rules or got_count != expect_count:
            fails.append((label,
                          "实际命中 %s x%d，期望 %s x%d" % (
                              ",".join(sorted(got_rules)) or "-", got_count,
                              ",".join(sorted(expect_rules)) or "-", expect_count),
                          expect_rules, got_rules))
        else:
            print("  [PASS] %s" % label)

    shutil.rmtree(TMP, ignore_errors=True)
    # ---- 不变式：js_comment_mask 必须与原文等长且等行数 ----
    # 它要和 mask_js 按**同一列号**配对使用（R4 = 代码掩码行尾有 // 且 注释掩码同位置有内容）
    # ⇒ 长度不等 ⇒ 之后所有列号全部错位 ⇒ R4 判定不可信（假绿/假红）。
    total += 1
    _samples = [
        "const a = 1; // x\n",
        "/foo/.test(a)\n",
        "/* block */ const b = 2 // t\n",
        "// head\nfunction f() { return 1 }\n",
        "const s = `a//b`; // tail\n",
    ]
    _bad = [s for s in _samples
            if len(J.js_comment_mask(s)) != len(s)
            or J.js_comment_mask(s).count("\n") != s.count("\n")]
    ok = not _bad
    print("  [%s] %-30s %s" % ("PASS" if ok else "FAIL",
                                "注释掩码等长等行", _bad or "全部一致"))
    if not ok:
        fails.append("js_comment_mask 与原文不等长/不等行: %r" % (_bad,))

    # ---- 不变式：注释掩码里不能冒出假的 "//"（接缝/块内）----
    total += 1
    _c = J.js_comment_mask("/* a */ /* b */ const x = 1 // real\n")
    ok = _c.count("//") == 1
    print("  [%s] %-30s mask=%r" % ("PASS" if ok else "FAIL",
                                     "接缝不冒假 //", _c))
    if not ok:
        fails.append("注释掩码接缝冒出假 //: %r" % _c)


    print("=" * 60)
    print("Total: %d/%d (%.0f%%)" % (total - len(fails), total,
                                     100.0 * (total - len(fails)) / total))
    if fails:
        print("FAIL  存在形态漏报：")
        for label, got, expect, got_rules in fails:
            print("  %s -> %s（期望 %s）" % (label, got, expect))
        return 1
    print("ALL PASS：R1/R2/R4 检出无盲区")
    return 0


if __name__ == "__main__":
    sys.exit(main())
