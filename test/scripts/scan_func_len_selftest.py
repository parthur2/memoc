#!/usr/bin/env python3
"""scan_func_len_selftest.py —— 闸门自身的回归测试（scan_func_len.py 能不能抓到该抓的）。

为什么要有这个：闸门最大的风险不是「报红」，是**恒绿** ——
识别形态漏了一种 ⇒ 那种形态里的超长函数永远抓不到 ⇒ 闸门看着在跑，实际是空的。
本脚本造一批 JS/TS 函数形态样本 + 一个真超长的嵌套函数，逐条断言扫描器能识别。

跑法：python test/scripts/scan_func_len_selftest.py
退出码：0 = 全过；1 = 有形态漏报。
"""
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.stdout.reconfigure(encoding="utf-8", errors="replace")

import scan_func_len as F

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TMP = os.path.join(ROOT, "tmp", "_func_len_selftest")

# 每项：(形态名, 源码, 期望识别到的函数名)
SHAPES = [
    ("function 声明", "export default function App() {\n  return 1;\n}\n", ["App"]),
    ("具名 function 声明", "function helper(a, b) {\n  return a + b;\n}\n", ["helper"]),
    ("async function", "async function fetchIt(url) {\n  return url;\n}\n", ["fetchIt"]),
    ("箭头函数（带参数括号）", "const build = (a, b) => {\n  return a + b;\n};\n", ["build"]),
    ("箭头函数（单参数无括号）", "const twice = x => {\n  return x * 2;\n};\n", ["twice"]),
    ("async 箭头函数", "const load = async (id) => {\n  return id;\n};\n", ["load"]),
    ("箭头函数带类型标注（TS）",
     "const pick = (v: string): number => {\n  return v.length;\n};\n", ["pick"]),
    ("箭头函数带返回类型标注（TS）",
     "const pick3 = (v: string): number => {\n  return v.length;\n};\n", ["pick3"]),
    ("函数表达式赋给变量", "const fn = function (a) {\n  return a;\n};\n", ["fn"]),
    ("具名函数表达式", "const fn2 = function inner(a) {\n  return a;\n};\n", ["fn2"]),
    ("对象方法", "const obj = {\n  handle(msg) {\n    return msg;\n  },\n};\n", ["handle"]),
    ("async 对象方法", "const obj2 = {\n  async handle(msg) {\n    return msg;\n  },\n};\n", ["handle"]),
    ("getter / setter", "const o3 = {\n  get value() {\n    return 1;\n  },\n};\n", ["value"]),
    ("class 方法", "class Store {\n  constructor() {\n    this.x = 1;\n  }\n\n"
     "  read() {\n    return this.x;\n  }\n}\n", ["constructor", "read"]),
    ("static class 方法", "class S {\n  static make() {\n    return 1;\n  }\n}\n", ["make"]),
    ("导出 const 箭头", "export const pick2 = (v) => {\n  return v;\n};\n", ["pick2"]),
    ("控制关键字不是函数", "if (x) {\n  run();\n}\nwhile (y) {\n  run();\n}\n", []),
]


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def main():
    if os.path.isdir(TMP):
        shutil.rmtree(TMP, ignore_errors=True)
    os.makedirs(TMP, exist_ok=True)

    fails = []
    total = 0
    for label, body, expect in SHAPES:
        p = os.path.join(TMP, "probe.js")
        write(p, body)
        found = [n for n, ln, t, b in F.scan_js(p)]
        total += 1
        missing = [x for x in expect if x not in found]
        extra = [x for x in found if x not in expect]
        ok = not missing and not extra
        print("  [%s] %-30s 识别到 %s" % ("PASS" if ok else "FAIL", label, ",".join(found) or "(无)"))
        if not ok:
            fails.append("%s（缺 %s / 多 %s）" % (label, missing, extra))

    # 嵌套函数：外层里的内层函数同样要被抓到（只认外层就跳过整个函数体 ⇒ 恒绿）
    p = os.path.join(TMP, "nested.js")
    write(p, "function outer() {\n  function inner() {\n"
            + "    const x = 1;\n" * 55
            + "  }\n  return inner;\n}\n")
    found = F.scan_js(p)
    names = [n for n, ln, t, b in found]
    inner = [t for n, ln, t, b in found if n == "inner"]
    total += 1
    ok = "inner" in names and inner and inner[0] > 50
    print("  [%s] %-30s 识别到 %s（inner=%s 行）" % (
        "PASS" if ok else "FAIL", "嵌套函数要能抓到", ",".join(names), inner[0] if inner else "-"))
    if not ok:
        fails.append("嵌套函数未被抓到")

    # 真超长函数必须报出来（闸门能报红，而不是恒绿）
    # ---- 不变式：掩码必须与原文等长且等行数 ----
    # 掩码错位（长度不等）⇒ 按列号配对全错 ⇒ 函数体范围算错 ⇒ 一切读数漂移。
    total += 1
    _samples = [
        "const a = 1; // x\n",
        "/foo{2}/.test(x)\n",
        "/* block */ const b = 2\n",
        "x\n/ 2 / y\n",
        "const s = `a${b}c`; // tail\n",
    ]
    _bad = [s for s in _samples
            if len(F.mask_js(s)) != len(s)
            or F.mask_js(s).count("\n") != s.count("\n")]
    ok = not _bad
    print("  [%s] %-30s %s" % ("PASS" if ok else "FAIL",
                                "掩码与原文等长等行", _bad or "全部一致"))
    if not ok:
        fails.append("mask_js 与原文不等长/不等行: %r" % (_bad,))

    # ---- 不变式：行首正则必须被遮罩 ----
    # 漏判行首正则 ⇒ 正则里的 { } 漏进掩码 ⇒ 括号配对错 ⇒ 函数长度读数漂移。
    total += 1
    _m = F.mask_js("/foo{2}/.test(x)\n")
    ok = ("{" not in _m) and ("foo" not in _m)
    print("  [%s] %-30s mask=%r" % ("PASS" if ok else "FAIL",
                                     "行首正则被完整遮罩", _m))
    if not ok:
        fails.append("行首正则没被遮罩: %r" % _m)


    p = os.path.join(TMP, "long.js")
    write(p, "function longOne() {\n" + "  const x = 1;\n" * 60 + "}\n")
    found = F.scan_js(p)
    total += 1
    ok = any(t > 50 for n, ln, t, b in found)
    print("  [%s] %-30s total=%s" % ("PASS" if ok else "FAIL", "超长函数要能报出来",
                                     [t for n, ln, t, b in found]))
    if not ok:
        fails.append("超长函数没报出来")

    # 解构参数：参数的花括号在函数体 '{' 之前 ⇒ 从行首配平会提前归零 ⇒ 量成 1 行
    p = os.path.join(TMP, "destr.js")
    write(p, "function f({ a, b }) {\n" + "  const x = 1;\n" * 55 + "}\n"
            + "function g(o = {x:1}) {\n" + "  const y = 2;\n" * 55 + "}\n"
            + "const h = ({k}) => {\n" + "  const z = 3;\n" * 55 + "}\n")
    found = F.scan_js(p)
    got = {n: t for n, ln, t, b in found}
    total += 1
    ok = all(got.get(k, 0) > 50 for k in ("f", "g", "h"))
    print("  [%s] %-30s %s" % ("PASS" if ok else "FAIL", "解构/默认参数要能量到", got))
    if not ok:
        fails.append("解构/默认参数函数被量成 1 行")

    # markdown 代码围栏：``` 出现在**正则字面量**里，不是模板串
    #   ⇒ 若先遮罩字符串再遮罩正则，反引号会被当模板串起点 ⇒ 整段代码被吃掉
    p = os.path.join(TMP, "fence.js")
    write(p, "function readFence(lines, i) {\n"
            "  const fence = /^```\\s*([A-Za-z0-9_+\\-]*)\\s*$/.exec(lines[i])\n"
            "  if (!fence) return null\n"
            + "  const pad = 1\n" * 55
            + "  return fence\n}\n")
    found = F.scan_js(p)
    got = {n: t for n, ln, t, b in found}
    total += 1
    ok = got.get("readFence", 0) > 50
    print("  [%s] %-30s %s" % ("PASS" if ok else "FAIL", "围栏正则不能被吃掉", got))
    if not ok:
        fails.append("markdown 围栏正则被当模板串吃掉（函数被量短）")

    shutil.rmtree(TMP, ignore_errors=True)

    print("---- %d 项形态自测，失败 %d 项 ----" % (total, len(fails)))
    if fails:
        for f in fails:
            print("  FAIL: %s" % f)
        print("FAIL  闸门存在识别盲区（恒绿风险）")
        return 1
    print("ALL PASS：闸门识别无盲区")
    return 0


if __name__ == "__main__":
    sys.exit(main())
