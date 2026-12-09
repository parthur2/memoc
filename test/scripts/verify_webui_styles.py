# -*- coding: utf-8 -*-
"""verify_webui_styles.py —— 前端样式层的结构自检（拆分后「没接线」的唯一护栏）。

验什么：
    ① **孤儿检查**：每个 .scss 都必须被引用到 ——
       入口（main.jsx 里 import 的）或某个 @use 指向的分片。
       🔴 为什么要这条：孤儿分片**不会让构建报错**，只是静默不生效
       （拆了但忘了在入口 @use ⇒ 样式整段丢失，编译全绿、页面白板）。
    ② **断链检查**：每个 @use 的路径必须能解析到真实文件。
    ③ **30KB 红线**：每个 .scss ≤ 30KB（AGENTS.md 二、禁止屎山规则）。

用法：python test/scripts/verify_webui_scope.py 的姊妹脚本 —— 本脚本
      python test/scripts/verify_webui_styles.py   （退出码 = 失败项数）
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WEBUI = os.path.join(ROOT, "webui")
STYLES = os.path.join(WEBUI, "src", "styles")
MAIN_JSX = os.path.join(WEBUI, "src", "main.jsx")
LIMIT = 30 * 1024

USE_RE = re.compile(r"""@use\s+['"]([^'"]+)['"]""")
IMPORT_RE = re.compile(r"""import\s+['"]([^'"]+\.scss)['"]""")

FAILS = []


def log(*a):
    print(" ".join(str(x) for x in a), flush=True)


def collect_scss(root):
    out = []
    for dp, dn, fn in os.walk(root):
        dn[:] = [d for d in dn if d not in ("node_modules", "dist", "tmp")]
        for f in sorted(fn):
            if f.endswith(".scss"):
                out.append(os.path.join(dp, f))
    return out


def resolve(base_file, spec):
    """@use './x' ⇒ 绝对路径（Sass 省略扩展名 → 补 .scss）。"""
    p = os.path.normpath(os.path.join(os.path.dirname(base_file), spec))
    if os.path.isfile(p):
        return p
    if os.path.isfile(p + ".scss"):
        return p + ".scss"
    if os.path.isfile(os.path.join(p, "_index.scss")):
        return os.path.join(p, "_index.scss")
    return None


def main():
    if not os.path.isdir(STYLES):
        log("FAIL  样式目录不存在: %s" % STYLES)
        return 1
    files = collect_scss(STYLES)

    # ---- 入口：main.jsx 里 import 的 .scss ----
    main_src = open(MAIN_JSX, encoding="utf-8").read()
    entries = []
    for spec in IMPORT_RE.findall(main_src):
        p = resolve(MAIN_JSX, spec)
        if p:
            entries.append(p)
        else:
            FAILS.append("main.jsx import 的样式不存在: %s" % spec)

    # ---- @use 图 ----
    referenced = set(entries)
    for f in files:
        src = open(f, encoding="utf-8").read()
        for spec in USE_RE.findall(src):
            p = resolve(f, spec)
            if p is None:
                FAILS.append("@use 断链: %s → %s" % (os.path.relpath(f, ROOT), spec))
            else:
                referenced.add(p)

    # ---- 孤儿分片 ----
    orphans = [f for f in files if f not in referenced]
    for f in orphans:
        FAILS.append("孤儿分片（没有任何入口/分片引用它 ⇒ 静默不生效）: %s"
                     % os.path.relpath(f, ROOT).replace("\\", "/"))

    # ---- 30KB 红线 ----
    for f in files:
        sz = os.path.getsize(f)
        if sz > LIMIT:
            FAILS.append("超 30KB: %s (%d B)" % (os.path.relpath(f, ROOT).replace("\\", "/"), sz))

    log("---- 样式 %d 个 / 入口 %d 个 ----" % (len(files), len(entries)))
    for e in sorted(entries):
        log("  入口: %s" % os.path.relpath(e, ROOT).replace("\\", "/"))
    if FAILS:
        for x in FAILS:
            log("FAIL  " + x)
        log("存在 %d 处问题" % len(FAILS))
        return len(FAILS)
    log("ALL PASS：样式无孤儿分片 / 无 @use 断链 / 全部 <= 30KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
