#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""scan_js_props_contract.py —— 前端「props 契约」闸门（防解构出 undefined 的静默 bug）。

为什么需要它（真实事故，2026-10-25）：
    把 App.jsx 的大对象字面量拆成若干 props 工厂时，误把**模块级 import**
    （DRAFT_SID / pickFiles / projectsOfWorkspace / readTextFile / setSessionModel）
    也写进了 `const { … } = app` 的解构列表 —— 而 `app`（useAppBundle 的合并结果）
    根本不提供这些键 ⇒ 解构出来是 undefined ⇒ 模块 import 被遮蔽
    ⇒ 渲染期 `projectsOfWorkspace(...)` 直接 TypeError ⇒ **React 整树崩 ⇒ 应用白屏**。

    为什么其它闸门抓不到：
      · vite / rollup：解构出 undefined 不报错（只报「引用了但没绑定的标识符」）。
      · verify_webui_scope.py：只查「未绑定的自由变量」—— 这些名字**有绑定**（解构出来的），
        只是**绑定到了不存在的属性** ⇒ 一律放行。
      · e2e 源码文本契约：查的是源码文本，不是运行时取值。
    ⇒ 只有「**生产者契约**」视角能抓住：被解构的名字，生产者到底给不给。

验什么：
    R1 app 契约：App.jsx 里所有 `const { … } = app` 的名字 ⊆ useAppBundle() 返回对象的键集合
       （键集合沿「函数返回值 / 局部对象 / 子 hook」递归展开求得）。
    R2 导入遮蔽：任一文件里**模块级 import** 的名字被 props-like 解构遮蔽 ⇒ 违规。
       （遮蔽要么让 import 变成死代码，要么让解构值静默变 undefined —— 两种都不该出现。）

退出码：0 = 全过；1 = 有违规（逐条打印 文件:行 + 说明）。
用法：python test/scripts/scan_js_props_contract.py [扫描根目录]
      （默认扫 webui/src；给了目录就扫那个目录 —— 用于拿「坏副本」反向验证本检查有效）
"""
import os
import re
import sys

# Windows 控制台默认 GBK ⇒ 输出含「⇒」等符号会 UnicodeEncodeError。
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "webui", "src")

# app 状态包由这 6 个 hook 合并而成（见 App.jsx 的 useAppBundle）。
APP_HOOKS = [
    ("useAppState", os.path.join("app", "useAppState.js")),
    ("useAppDrafts", os.path.join("app", "useAppDrafts.js")),
    ("useAppQueue", os.path.join("app", "useAppQueue.js")),
    ("useAppChat", os.path.join("app", "useAppChat.js")),
    ("useAppRuntime", os.path.join("app", "useAppRuntime.js")),
    ("useAppActions", os.path.join("app", "useAppActions.js")),
]
APP_CONSUMER = "App.jsx"
BUNDLE_FUNC = "useAppBundle"

# props-like 变量名（解构源）：这些名字是「从别的对象拿字段」的常见来源。
PROPS_LIKE = {"props", "app", "opts", "options", "p", "ctx", "state"}


# --------------------------------------------------------------------------
# 词法：注释 / 字符串 / 正则 → 空格（**长度与行数保持不变**，行号才准）
# --------------------------------------------------------------------------
_REGEX_PREV = set("(,=:[!&|?{};+-*%~^<>")   # 这些字符后面出现的 / 更可能是正则字面量


def strip_js(text):
    """把注释、字符串、正则字面量替换成空格；换行保留 ⇒ 长度/行号不变。"""
    out = list(text)
    i = 0
    n = len(text)
    prev_significant = ""

    def blank(a, b):
        for k in range(a, b):
            if out[k] not in "\r\n":
                out[k] = " "

    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            blank(i, j)
            i = j
            continue
        if c in "\"'`":
            q = c
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == q:
                    break
                j += 1
            blank(i + 1, min(j, n))
            if j < n:
                out[j] = q           # 保留右引号（配对判断用）
            i = j + 1
            prev_significant = q
            continue
        if c == "/" and (prev_significant in _REGEX_PREV or prev_significant == ""):
            # 可能是正则字面量：扫到未转义的右斜杠
            j = i + 1
            in_class = False
            ok = False
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == "[":
                    in_class = True
                elif text[j] == "]":
                    in_class = False
                elif text[j] == "/" and not in_class:
                    ok = True
                    break
                elif text[j] in "\r\n":
                    break
                j += 1
            if ok:
                blank(i, j + 1)
                i = j + 1
                prev_significant = "/"
                continue
        if not c.isspace():
            prev_significant = c
        i += 1
    return "".join(out)


def read_text(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def line_of(text, index):
    return text.count("\n", 0, index) + 1


def js_files(src_root):
    for dirpath, dirs, files in os.walk(src_root):
        dirs[:] = [d for d in dirs if d not in ("node_modules", "dist", "tmp", "__pycache__")]
        for fn in sorted(files):
            if fn.endswith((".js", ".jsx")):
                yield os.path.join(dirpath, fn)


# --------------------------------------------------------------------------
# 对象字面量 / 函数体解析
# --------------------------------------------------------------------------
def match_brace(text, open_idx):
    """给定 '{' 下标，返回配对 '}' 下标。"""
    depth = 0
    i = open_idx
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def split_top_level(body):
    parts = []
    depth = 0
    cur = []
    for ch in body:
        if ch in "{[(":
            depth += 1
        elif ch in "}])":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    parts.append("".join(cur))
    return parts


def literal_entries(body):
    """对象字面量正文 → [(kind, name)]；kind ∈ {key, spread}。"""
    out = []
    for part in split_top_level(body):
        p = part.strip()
        if not p:
            continue
        if p.startswith("..."):
            nm = p[3:].strip()
            if re.fullmatch(r"[A-Za-z_$][\w$]*", nm):
                out.append(("spread", nm))
            continue
        m = re.match(r"^([A-Za-z_$][\w$]*)\s*:", p)
        if m:
            out.append(("key", m.group(1)))
            continue
        m = re.match(r"^([A-Za-z_$][\w$]*)$", p)
        if m:
            out.append(("key", m.group(1)))
    return out


def object_literal_body(text, open_idx):
    end = match_brace(text, open_idx)
    if end < 0:
        return None
    return text[open_idx + 1:end]


def function_body_span(text, func_name):
    """`function <name>` 的函数体（不含大括号）。"""
    m = re.search(r"\bfunction\s+%s\s*\(" % re.escape(func_name), text)
    if not m:
        return None
    brace = text.find("{", m.end())
    if brace < 0:
        return None
    body = object_literal_body(text, brace)
    if body is None:
        return None
    return body


def top_level_return_literal(body):
    """函数体**顶层**最后一个 `return { … }` 的正文（嵌套函数里的 return 不算）。"""
    depth = 0
    i = 0
    n = len(body)
    found = None
    while i < n:
        ch = body[i]
        if ch == "{":
            depth += 1
            i += 1
            continue
        if ch == "}":
            depth -= 1
            i += 1
            continue
        if depth == 0 and body.startswith("return", i) and _word_boundary(body, i + 6):
            j = i + 6
            while j < n and body[j] in " \t\r\n":
                j += 1
            if j < n and body[j] == "{":
                lit = object_literal_body(body, j)
                if lit is not None:
                    found = lit
                    i = j + 1
                    continue
        i += 1
    return found


def _word_boundary(text, i):
    if i >= len(text):
        return True
    return not (text[i].isalnum() or text[i] in "_$")


# --------------------------------------------------------------------------
# 键集合解析（跨文件、递归）
# --------------------------------------------------------------------------
def build_registry(src_root):
    """{函数名: (文件路径, 掩码文本)} —— 全部 .js/.jsx 里声明的函数。"""
    reg = {}
    for path in js_files(src_root):
        text = strip_js(read_text(path))
        for m in re.finditer(r"\bfunction\s+([A-Za-z_$][\w$]*)\s*\(", text):
            reg.setdefault(m.group(1), (path, text))
    return reg


def resolve_var_keys(text, var_name, registry, seen):
    """局部变量 `const x = {…}` / `const x = func(…)` → 它带来的键。"""
    if var_name in seen:
        return set()
    seen = seen | {var_name}
    m = re.search(r"\b(?:const|let|var)\s+%s\s*=\s*\{" % re.escape(var_name), text)
    if m:
        brace = text.index("{", m.end() - 1)
        body = object_literal_body(text, brace)
        if body is None:
            return set()
        keys = set()
        for kind, nm in literal_entries(body):
            if kind == "key":
                keys.add(nm)
            else:
                keys |= resolve_var_keys(text, nm, registry, seen)
        return keys
    m = re.search(r"\b(?:const|let|var)\s+%s\s*=\s*([A-Za-z_$][\w$]*)\s*\(" % re.escape(var_name), text)
    if m:
        return func_return_keys(m.group(1), registry, seen)
    return set()


def func_return_keys(func_name, registry, seen=frozenset()):
    """某函数返回对象字面量的键集合（沿 ...spread 递归展开）。"""
    if func_name in seen:
        return set()
    entry = registry.get(func_name)
    if not entry:
        return set()
    _path, text = entry
    body = function_body_span(text, func_name)
    if body is None:
        return set()
    lit = top_level_return_literal(body)
    if lit is None:
        return set()
    keys = set()
    for kind, nm in literal_entries(lit):
        if kind == "key":
            keys.add(nm)
        else:
            keys |= resolve_var_keys(text, nm, registry, seen | {func_name})
    return keys


def app_bundle_keys(src_root, registry=None):
    """useAppBundle() 返回对象的键集合。"""
    registry = registry if registry is not None else build_registry(src_root)
    return func_return_keys(BUNDLE_FUNC, registry)


# --------------------------------------------------------------------------
# 解构点 / import 解析
# --------------------------------------------------------------------------
def destructured_names(text, sources):
    """`const { a, b } = <source>`（source ∈ sources）里的名字 + 位置。"""
    hits = []
    for m in re.finditer(r"const\s*\{([^}]*)\}\s*=\s*([A-Za-z_$][\w$]*)", text):
        if m.group(2) not in sources:
            continue
        for part in m.group(1).split(","):
            p = part.strip()
            if not p:
                continue
            p = p.split("=")[0].strip()          # 默认值
            p = p.split(":")[-1].strip()           # 重命名 { a: b }
            if re.fullmatch(r"[A-Za-z_$][\w$]*", p):
                hits.append((p, m.group(2), m.start()))
    return hits


def imported_names(text):
    """模块级 import 引入的名字。"""
    names = set()
    for m in re.finditer(r"import\s+([^;]*?)\s+from\s+['\"]", text, re.S):
        clause = m.group(1)
        for brace in re.finditer(r"\{([^}]*)\}", clause):
            for part in brace.group(1).split(","):
                p = part.strip()
                if not p:
                    continue
                p = p.split(" as ")[-1].strip()
                if re.fullmatch(r"[A-Za-z_$][\w$]*", p):
                    names.add(p)
        head = re.sub(r"\{[^}]*\}", "", clause)
        head = head.replace(",", " ").strip()
        for part in head.split():
            if part in ("as", "type"):
                continue
            if re.fullmatch(r"[A-Za-z_$][\w$]*", part):
                names.add(part)
    return names


# --------------------------------------------------------------------------
# 两条规则
# --------------------------------------------------------------------------
def check_app_contract(src_root, registry=None):
    """R1：App.jsx 从 app 解构的名字，必须是 useAppBundle() 真的提供的键。"""
    out = []
    consumer = os.path.join(src_root, APP_CONSUMER)
    if not os.path.isfile(consumer):
        return out
    text = strip_js(read_text(consumer))
    have = app_bundle_keys(src_root, registry)
    for name, _src, pos in destructured_names(text, {"app"}):
        if name not in have:
            out.append({
                "file": APP_CONSUMER,
                "line": line_of(text, pos),
                "rule": "R1",
                "msg": "从 app 解构了 %r，但 useAppBundle() 不返回这个键 ⇒ 解构出来是 undefined"
                       % name,
            })
    return out


def check_import_shadowing(src_root):
    """R2：模块级 import 的名字被 props-like 解构遮蔽。"""
    out = []
    for path in js_files(src_root):
        text = strip_js(read_text(path))
        imps = imported_names(text)
        if not imps:
            continue
        rel = os.path.relpath(path, src_root).replace("\\", "/")
        for name, source, pos in destructured_names(text, PROPS_LIKE):
            if name in imps:
                out.append({
                    "file": rel,
                    "line": line_of(text, pos),
                    "rule": "R2",
                    "msg": "模块 import 的 %r 被 `const { %r } = %s` 遮蔽 ⇒ "
                           "要么 import 成了死代码，要么解构值是 undefined"
                           % (name, name, source),
                })
    return out


def scan(src_root):
    registry = build_registry(src_root)
    out = []
    out += check_app_contract(src_root, registry)
    out += check_import_shadowing(src_root)
    out.sort(key=lambda d: (d["file"], d["line"], d["rule"]))
    return out


def main():
    src_root = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else SRC
    if not os.path.isdir(src_root):
        print("FAIL  扫描根目录不存在：%s" % src_root)
        return 1
    violations = scan(src_root)
    for v in violations:
        print("FAIL  %s:%d [%s] %s" % (v["file"], v["line"], v["rule"], v["msg"]))
    if violations:
        print("---- props 契约闸门：%d 处违规 ----" % len(violations))
        return 1
    print("ALL PASS：前端 props 契约无违规（app 解构名都由生产者提供；无 import 被解构遮蔽）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
