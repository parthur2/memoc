#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""run_http_static_test.py —— L3 闸门驱动：本地事件服务器「静态文件端点 /static」独立验证。

被测对象 = src/midware/http/http_events_static.{h,cpp}（纯函数层）
         + src/midware/http/http_events_static_serve.cpp（应答层）
         + src/midware/http/http_events{,_conn,_ws}.cpp（连接层 / WS 通道）
零外部依赖（不链 CEF / sqlite3 / OpenSSL）⇒ 可独立编译、独立跑。

跑法：python test/scripts/http_static/run_http_static_test.py
产物：build/http_static_test/Release/http_static_test.exe（源码比产物新 ⇒ 自动重编）
三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)（没装 cmake / 没装 VS 生成器 ⇒ 2，不算红）。
"""
import os
import re
import shutil
import subprocess
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:  # noqa: BLE001
    pass

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
SRC_DIR = HERE
BUILD_DIR = os.path.join(ROOT, "build", "http_static_test")
EXE = os.path.join(BUILD_DIR, "Release", "http_static_test.exe")

# cmake 查找顺序：PATH → pip 装的 cmake（Windows 上 pip 版 cmake.exe 常常不在 PATH）。
CMAKE_CANDIDATES = ("cmake", r"<USERPROFILE>\AppData\Local\Python\pythoncore-3.14-64\Scripts\cmake.exe")


def find_cmake():
    """找一个能用的 cmake ⇒ 路径或 None。"""
    for cand in CMAKE_CANDIDATES:
        if cand == "cmake":
            p = shutil.which("cmake")
            if p:
                return p
        elif os.path.exists(cand):
            return cand
    return None


def newer_than_exe(paths):
    """源文件是否比现成的 exe 新 ⇒ 需要重编。"""
    if not os.path.exists(EXE):
        return True
    exe_mtime = os.path.getmtime(EXE)
    for p in paths:
        if os.path.exists(p) and os.path.getmtime(p) > exe_mtime:
            return True
    return False


def run_capture(args, timeout):
    """跑子进程并按 UTF-8 解码（子进程的输出是 UTF-8 中文断言名）。

    🔴 不能用 text=True 让 Python 按 locale 解码：Windows 默认 GBK ⇒
    遇到 UTF-8 中文断言名报 UnicodeDecodeError ⇒ 读不到断言统计 ⇒ 闸门假红。
    """
    return subprocess.run(args, capture_output=True, encoding="utf-8",
                          errors="replace", timeout=timeout)


def build(cmake, sources):
    """configure + build ⇒ True/False（失败打印最后 25 行日志）。"""
    os.makedirs(BUILD_DIR, exist_ok=True)
    cfg = run_capture([cmake, "-S", SRC_DIR, "-B", BUILD_DIR,
                       "-G", "Visual Studio 18 2026", "-A", "x64"], timeout=600)
    if cfg.returncode != 0:
        print((cfg.stdout or "")[-2000:])
        print((cfg.stderr or "")[-2000:])
        return False
    bld = run_capture([cmake, "--build", BUILD_DIR, "--config", "Release"], timeout=900)
    if bld.returncode != 0:
        print((bld.stdout or "")[-2500:])
        print((bld.stderr or "")[-2500:])
        return False
    return True


def main():
    print("=== http_static_test（本地事件服务器：静态文件端点 /static 独立验证）===")
    cmake = find_cmake()
    if not cmake:
        print("[INFRA] 找不到 cmake ⇒ 跳过（装 cmake 或用 VS 生成器）")
        return 2
    sources = [os.path.join(HERE, "http_static_test.cpp"),
               os.path.join(ROOT, "src", "midware", "http", "http_events_static.cpp")]
    if newer_than_exe(sources):
        print("[..] 构建 http_static_test …")
        if not build(cmake, sources):
            print("FAIL  构建失败")
            return 1
    if not os.path.exists(EXE):
        print("FAIL  产物不存在：%s" % EXE)
        return 1
    run = run_capture([EXE], timeout=300)
    out = run.stdout or ""
    for line in out.splitlines():
        if line.startswith("FAIL") or line.strip().startswith("----"):
            print(line)
    m = re.search(r"PASS\s+(\d+)\s+FAIL\s+(\d+)", out)
    if not m:
        print("FAIL  读不到断言统计（测试没正常跑完）")
        print(out[-1500:])
        return 1
    passed, failed = int(m.group(1)), int(m.group(2))
    if failed:
        print("FAIL  %d 条断言失败" % failed)
        for line in out.splitlines():
            if line.startswith("FAIL"):
                print("   " + line)
        return 1
    print("PASS  %d 条断言全过（静态端点：200/401/403/404/HEAD + 中文路径）" % passed)
    return 0


if __name__ == "__main__":
    sys.exit(main())
