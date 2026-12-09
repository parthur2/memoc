#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_handle_ownership.py —— 静态契约闸门：句柄必须有明确的归属人（不许被丢弃）。

守的是第九轮内存泄露审查的 P0-4 / P0-5：
    P0-4 Windows 线程句柄：CreateThread 的返回值被丢弃（`if (CreateThread(...) == NULL)`）
         ⇒ 每跑一次 exec 就漏一个内核对象（进程的句柄表只涨不落）。
    P0-5 TLS socket 句柄：tlsHandshake 把 fd 作废（= kInvalidSocket）却不 closesocket
         ⇒ socket 句柄 + TCP 连接一起漏，而且**谁也关不掉它**（作废 = 句柄值被抹掉）。

本闸门验什么（读源码 + 匹配）：
    H1 全仓扫描：CreateThread 的返回值必须被赋值给变量（不许丢弃式写法）
    H2 握手失败时 socket 的归属：tlsHandshake 里不许出现 kInvalidSocket（它不拥有 fd）
    H3 connectAndSend 的握手失败分支必须 closesocket（socket 归它关）

三态：PASS(0) / FAIL(1)。
跑法：python test/scripts/verify_handle_ownership.py
"""
import os
import re
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "src")
SKIP_DIRS = {"third_party", "thirdparty", "build", "dist", "node_modules", "__pycache__"}
EXT = (".cpp", ".h", ".hpp", ".cc")

PASS = 0
FAIL = 0


def ok(name, detail=""):
    global PASS
    PASS += 1
    print("PASS  %s %s" % (name, detail))


def bad(name, detail=""):
    global FAIL
    FAIL += 1
    print("FAIL  %s %s" % (name, detail))


def cpp_files(root):
    """全仓自研 C++ 源文件（跳过三方与产物目录）。"""
    out = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for fn in filenames:
            if fn.endswith(EXT):
                out.append(os.path.join(dirpath, fn))
    return out


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


def func_body(text, signature):
    """按大括号配对截出某个函数的函数体（找不到返回 None）。"""
    i = text.find(signature)
    if i < 0:
        return None
    j = text.find("{", i)
    if j < 0:
        return None
    depth = 0
    for k in range(j, len(text)):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[j:k + 1]
    return None


def find_func(sources, signature):
    """全仓找某个函数 ⇒ (文件路径, 函数体)；找不到返回 (None, None)。"""
    for path in sources:
        body = func_body(read(path), signature)
        if body is not None:
            return path, body
    return None, None


def check_create_thread(sources):
    """H1：CreateThread 的返回值必须被赋值（不许丢弃）。"""
    bads = []
    for path in sources:
        for lineno, line in enumerate(read(path).splitlines(), 1):
            if "CreateThread(" not in line:
                continue
            if re.search(r"=\s*CreateThread\s*\(", line):
                continue
            bads.append("%s:%d  %s" % (os.path.relpath(path, ROOT), lineno, line.strip()))
    if bads:
        bad("H1 CreateThread 的返回值必须被赋值（不许丢弃句柄）",
            "共 %d 处：%s" % (len(bads), " | ".join(bads)))
    else:
        ok("H1 CreateThread 的返回值必须被赋值（不许丢弃句柄）",
           "全仓 %d 个源文件扫描通过" % len(sources))


def check_tls_socket_owner(sources):
    """H2/H3：TLS 握手失败时 socket 的归属必须清楚。"""
    _, hs = find_func(sources, "bool tlsHandshake(")
    if hs is None:
        bad("H2 tlsHandshake 不许作废 fd（它不拥有 socket）", "全仓找不到 tlsHandshake")
    elif "kInvalidSocket" in hs:
        bad("H2 tlsHandshake 不许作废 fd（它不拥有 socket）",
            "函数体里出现 kInvalidSocket ⇒ socket 谁也关不掉")
    else:
        ok("H2 tlsHandshake 不许作废 fd（它不拥有 socket）", "函数体干净")

    path, cs = find_func(sources, "bool connectAndSend(")
    if cs is None:
        bad("H3 connectAndSend 的握手失败分支必须 closesocket", "全仓找不到 connectAndSend")
    elif "closesocket" not in cs:
        bad("H3 connectAndSend 的握手失败分支必须 closesocket",
            "%s：函数体里没有 closesocket" % (os.path.relpath(path, ROOT) if path else "?"))
    else:
        ok("H3 connectAndSend 的握手失败分支必须 closesocket", "socket 归属明确")


def main():
    sources = cpp_files(SRC)
    if not sources:
        bad("扫到源文件", "src 下没找到 C++ 文件")
        return 1
    check_create_thread(sources)
    check_tls_socket_owner(sources)
    print("=== 句柄归属：%d PASS / %d FAIL ===" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
