# -*- coding: utf-8 -*-
"""verify_webui_scope.py —— 前端源码的自由变量自检（漏 import 的编译期拦截）。

为什么需要：
    vite / rollup 对「引用了但本模块没绑定的标识符」不报错（当全局处理）⇒ 漏 import
    只在运行时炸。拆 App.jsx 时就踩过：漏了 HomePage 的 import，编译全绿、
    桌面端首屏白屏（ReferenceError）。本脚本用 babel 作用域分析在编译期就拦住它。

验什么：
    ① webui/src 下每个 .js/.jsx 的**模块级自由变量**必须为 0
       （浏览器 / Node 内建全局除外）
    ② 解析失败的源码文件（语法错）同样判失败

用法：python test/scripts/verify_webui_scope.py [扫描根目录]
      （默认扫 webui/src；给了目录就扫那个目录 —— 用于拿「坏副本」反向验证本检查有效）
退出码 = 失败文件数
依赖：webui/node_modules 里的 @babel/parser + @babel/traverse（vite 工具链带入）
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCAN = os.path.join(ROOT, "test", "scripts", "webui_scope_scan.mjs")
SRC = os.path.join(ROOT, "webui", "src")
if len(sys.argv) > 1:
    SRC = os.path.abspath(sys.argv[1])

FAILS = []


def log(*a):
    print(" ".join(str(x) for x in a), flush=True)


def main():
    if not os.path.isdir(SRC):
        log("FAIL  webui/src 不存在")
        return 1
    r = subprocess.run(["node", SCAN, SRC], capture_output=True, text=True,
                       encoding="utf-8", errors="replace")
    out = (r.stdout or "").strip().split("\n")
    if not out or out == [""]:
        log("FAIL  扫描器没有产出结果（node 报错？）")
        log(r.stderr or "")
        return 1

    total = 0
    for line in out:
        if ": " not in line:
            continue
        path, names = line.split(": ", 1)
        names = names.strip()
        total += 1
        if names:
            FAILS.append(path)
            log("FAIL  %s 有未绑定的自由变量: %s" % (path, names))
    log("---- 扫描 %d 个前端文件，%d 个存在自由变量 ----" % (total, len(FAILS)))
    if FAILS:
        for p in FAILS:
            log("  [FAIL] " + p)
        return len(FAILS)
    log("ALL PASS：前端源码无未绑定自由变量（漏 import 会被这里拦住）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
