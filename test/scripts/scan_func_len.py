#!/usr/bin/env python3
"""scan_func_len.py —— AGENTS.md「三·3.2 函数不得超过 50 行」的全仓机器闸门。

为什么要有这个闸门：仓库里已有的 scan_cpp_rules.py 只扫 src/ 下的自研 C++，
且只覆盖「函数体」口径 ⇒ test/ 下的测试代码与 webui/ 下的前端代码完全没被管，
前端出现 380 行的 App 组件、测试出现 474 行的 main() 都没人拦 ⇒ 规则事实上失效。

本脚本的口径（与 scan_cpp_rules.py 的 find_functions 同源，避免两套算法打架）：
  total = 闭合花括号行 - 签名首行 + 1     ← 判超限用这个（含签名，贴近人的观感）
  body  = 闭合花括号行 - 开括号行   + 1     ← 仅用于报告对照
  C++  : 按 #if/#else 两个预处理分支变体分别扫 ⇒ Windows / POSIX 两套实现都纳入
  JS/TS: function / 箭头函数 / 方法三类形态

排除产物目录（tmp / _backup / dist / node_modules / build 等）—— 那些不是源码。

跑法：python test/scripts/scan_func_len.py [--max-report N] [--json]
退出码：0 = 全过；1 = 有函数超 50 行。
"""
import argparse
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.stdout.reconfigure(encoding="utf-8", errors="replace")

import scan_cpp_rules as S

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

LIMIT = 50

# 产物 / 第三方 / 备份：不是源码，不归本规则管
SKIP_DIRS = {"third_party", "vendor", "node_modules", "build", "_logs", "_run",
             "dist", ".git", "tmp", "_backup", ".cache"}
CPP_EXT = (".cpp", ".h", ".hpp", ".cc")
JS_EXT = (".js", ".jsx", ".mjs", ".ts", ".tsx")


REGEX_PREV_OK = set("(,=:[!&|?{};+-*%^~<>")
REGEX_PREV_KW = ("return", "typeof", "case", "in", "of", "new", "delete",
                 "void", "instanceof", "do", "else", "yield", "await")


def _regex_end(text, i):
    """text[i] 处若是正则字面量，返回其结束 '/' 的下标；不是则返回 -1。

    必须先遮罩正则再遮罩字符串：markdown 代码围栏的正则里含 ```，
    若当成模板串起点就会把整段代码遮掉 ⇒ 遮罩吃进真实代码 ⇒ 报出假的函数长度。

    ⚠ 行首正则必须认出来：`/foo/.test(x)` 的 '/' 紧跟在换行之后，
    早先只回退空格/制表符 ⇒ 遇到 \n 就判 ok=False ⇒ 正则没被遮罩
    ⇒ 正则里的 { } 干扰括号配对 ⇒ 函数长度读数漂移。
    判定：'/' 紧跟换行 ⇒ 行首 ⇒ JS 里除法必有左操作数 ⇒ 只可能是正则。
    例外：`x\n/ 2 / y`（ASI 不插入 ⇒ 是除法）⇒ 用「/ 后不跟空白」排除。
    """
    j = i - 1
    while j >= 0 and text[j] in " \t":
        j -= 1
    if j < 0:
        ok = True
    elif text[j] == "\n":
        ok = (i + 1 < len(text)) and text[i + 1] not in " \t\r\n"
    else:
        c = text[j]
        if c.isalnum() or c in "_$":
            k = j
            while k >= 0 and (text[k].isalnum() or text[k] in "_$"):
                k -= 1
            ok = text[k + 1:j + 1] in REGEX_PREV_KW
        else:
            ok = c in REGEX_PREV_OK
    if not ok:
        return -1
    k = i + 1
    in_class = False
    while k < len(text):
        c = text[k]
        if c == "\\":
            k += 2
            continue
        if c == "[":
            in_class = True
        elif c == "]":
            in_class = False
        elif c == "/" and not in_class:
            return k
        elif c == "\n":
            return -1
        k += 1
    return -1
def mask_js(text):
    """屏蔽 JS/TS 的行注释、块注释、正则字面量与字符串/模板串，保留行数与花括号结构。"""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            if j < 0:
                j = n - 2
            seg = text[i:j + 2]
            out.append("".join(" " if ch != "\n" else "\n" for ch in seg))
            i = j + 2
            continue
        if c == "/":
            end = _regex_end(text, i)
            if end > 0:
                seg = text[i:end + 1]
                out.append("".join(" " if ch != "\n" else "\n" for ch in seg))
                i = end + 1
                continue
        if c in "\"'`":
            q = c
            out.append(" ")
            i += 1
            while i < n:
                if text[i] == "\\":
                    out.append("  ")
                    i += 2
                    continue
                if text[i] == q:
                    out.append(" ")
                    i += 1
                    break
                out.append(" " if text[i] != "\n" else "\n")
                i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def find_body_brace(masked, i, hi):
    """在第 i 行起的签名里定位**函数体**的 '{'；返回 (行下标, 列下标)，找不到返回 (-1, -1)。

    不能用「首行有没有 {」来判断：解构参数 `function f({a, b}) {` 的参数花括号
    会被当成函数体 ⇒ 配平提前归零 ⇒ 函数被量成 1 行 ⇒ 超长函数永远抓不到。
    规则：参数 '(' 使深度 +1，')' 减 1；深度归零后才遇到的 '{' 才是函数体。
    """
    depth = 0
    seen = False
    r = i
    while r < hi:
        seg = masked[r]
        k = 0
        while k < len(seg):
            ch = seg[k]
            if ch == "(":
                depth += 1
                seen = True
            elif ch == ")":
                if depth > 0:
                    depth -= 1
            elif ch == "=" and k + 1 < len(seg) and seg[k + 1] == ">":
                seen = True
                k += 1
            elif ch == "{" and seen and depth == 0:
                return r, k
            elif ch == ";" and seen and depth == 0:
                return -1, -1
            k += 1
        r += 1
    return -1, -1


def brace_scan(masked, open_line, open_col=0):
    """从 (open_line, open_col) 处的 '{' 起做花括号配平，返回闭合行下标（0 基）；配平不到返回 -1。

    必须带起始列：解构参数 `function f({a, b}) {` 那一行里，参数的花括号在函数体 '{' **之前**，
    从行首配平会先被参数的 '}' 归零 ⇒ 函数被量成 1 行 ⇒ 超长函数永远抓不到。
    """
    depth = 0
    started = False
    for r in range(open_line, len(masked)):
        seg = masked[r]
        k = open_col if r == open_line else 0
        while k < len(seg):
            ch = seg[k]
            if ch == "{":
                depth += 1
                started = True
            elif ch == "}":
                depth -= 1
                if started and depth == 0:
                    return r
            k += 1
    return -1


JS_FUNC = re.compile(
    r"^\s*(?:export\s+)?(?:default\s+)?(?:async\s+)?function\s*\*?\s*"
    r"([A-Za-z_$][A-Za-z0-9_$]*)\s*\(")
JS_ARROW = re.compile(
    r"^\s*(?:export\s+)?(?:const|let|var)\s+([A-Za-z_$][A-Za-z0-9_$]*)\s*"
    r"(?::[^=]+?)?=\s*(?:async\s*)?(?:\([^)]*\)|[A-Za-z_$][A-Za-z0-9_$]*)\s*"
    r"(?::[^=]+?)?=>\s*\{")
JS_FUNCEXPR = re.compile(
    r"^\s*(?:export\s+)?(?:const|let|var)\s+([A-Za-z_$][A-Za-z0-9_$]*)\s*"
    r"(?::[^=]+?)?=\s*(?:async\s*)?function\s*\*?\s*"
    r"(?:[A-Za-z_$][A-Za-z0-9_$]*\s*)?\(")
JS_METHOD = re.compile(
    r"^\s*(?:static\s+|async\s+|get\s+|set\s+)*([A-Za-z_$][A-Za-z0-9_$]*)\s*"
    r"\([^;]*\)\s*\{\s*$")
JS_CTRL = {"if", "for", "while", "switch", "catch", "return", "function", "do",
           "else", "try"}


def scan_js_ranges(path):
    """扫一个 JS/TS 文件，返回 [{name, sig_line, body_line, end_line}]（行号均为 0 基）。

    递归扫函数体内部：外层函数里再定义的函数同样是「函数」，
    只认外层就跳过整个函数体 ⇒ 嵌套的超长函数永远抓不到 ⇒ 闸门恒绿。
    """
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    masked = mask_js(text).split("\n")
    res = []
    n = len(masked)

    def scan_range(lo, hi):
        i = lo
        while i < hi:
            if not masked[i].strip():
                i += 1
                continue
            name = None
            m = JS_FUNC.match(masked[i])
            if m:
                name = m.group(1)
            else:
                m = JS_ARROW.match(masked[i])
                if m:
                    name = m.group(1)
                else:
                    m = JS_FUNCEXPR.match(masked[i])
                    if m:
                        name = m.group(1)
                    else:
                        m = JS_METHOD.match(masked[i])
                        if m and m.group(1) not in JS_CTRL:
                            name = m.group(1)
            if not name:
                i += 1
                continue
            brace_line, brace_col = find_body_brace(masked, i, hi)
            if brace_line < 0:
                i += 1
                continue
            end = brace_scan(masked, brace_line, brace_col)
            if end < 0:
                i = brace_line + 1
                continue
            res.append({"name": name, "sig_line": i,
                        "body_line": brace_line, "end_line": end})
            scan_range(brace_line + 1, end)
            i = end + 1

    scan_range(0, n)
    return res


def scan_js(path):
    """扫一个 JS/TS 文件，返回 [(函数名, 起始行(1基), total行数, body行数)]。"""
    return [(r["name"], r["sig_line"] + 1, r["end_line"] - r["sig_line"] + 1,
             r["end_line"] - r["body_line"] + 1) for r in scan_js_ranges(path)]


def scan_cpp(path):
    """扫一个 C++ 文件（两个预处理分支变体），返回 [(函数名, 起始行, total, body)]。"""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        lines = f.read().split("\n")
    best = {}
    for pick in (0, 1):
        keep = S.select_branches(lines, pick)
        for fn in S.find_functions(lines, keep):
            total = fn["body_end"] - fn["sig_start"] + 1
            body = fn["body_end"] - fn["body_start"] + 1
            prev = best.get(fn["name"])
            if prev is None or total > prev[2]:
                best[fn["name"]] = (fn["sig_start"] + 1, total, body)
    return [(n, v[0], v[1], v[2]) for n, v in best.items()]


def collect():
    """遍历全仓源码，返回 [(相对路径, 行号, 函数名, total, body, 语言)]。"""
    roots = [("src", CPP_EXT), ("test", CPP_EXT), ("webui", JS_EXT)]
    rows = []
    for base, exts in roots:
        root = os.path.join(ROOT, base)
        if not os.path.isdir(root):
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
            for fn in sorted(filenames):
                if not fn.endswith(exts):
                    continue
                path = os.path.join(dirpath, fn)
                try:
                    if fn.endswith(JS_EXT):
                        found = scan_js(path)
                        lang = "JS"
                    else:
                        found = scan_cpp(path)
                        lang = "C++"
                except Exception as exc:
                    print("[ERR] %s : %s" % (rel(path), exc))
                    continue
                rel_path = rel(path)
                for name, line, total, body in found:
                    rows.append((rel_path, line, name, total, body, lang))
    return rows


def rel(path):
    return os.path.relpath(path, ROOT)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max-report", type=int, default=200)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    rows = collect()
    over = [r for r in rows if r[3] > LIMIT]
    over.sort(key=lambda r: (-r[3], r[0], r[1]))

    if args.json:
        print(json.dumps([{"file": r[0], "line": r[1], "func": r[2],
                           "total": r[3], "body": r[4], "lang": r[5]} for r in over],
                         ensure_ascii=False, indent=2))
        return 1 if over else 0

    for rel_path, line, name, total, body, lang in over[:args.max_report]:
        print("  [L] %s:%d  函数 %s 共 %d 行 > %d（须按业务逻辑拆分）  [%s body=%d]" % (
            rel_path, line, name, total, LIMIT, lang, body))
    if len(over) > args.max_report:
        print("  ... 另有 %d 处未列出" % (len(over) - args.max_report))
    print("---- 扫过 %d 个源码文件，识别函数 %d 个，超 %d 行 %d 处 ----" % (
        len({r[0] for r in rows}), len(rows), LIMIT, len(over)))
    if over:
        print("FAIL  存在 AGENTS.md 三·3.2「函数不得超过 50 行」违规")
        return 1
    print("ALL PASS：所有函数均 <= %d 行" % LIMIT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
