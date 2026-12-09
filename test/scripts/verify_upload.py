"""verify_upload.py — 上传附件链路闸门（后端读文件 → 图片 base64 / 文本内联 / 10MB 上限）。

为什么要有这道闸门：附件内容改由**后端**读（前端内联二进制 ⇒ PNG 字节被当 UTF-8 解出来，
对话区就是一屏「������」）。这条链一旦断了，用户看到的还是「附件发出去了但模型没拿到」。
本闸门编出 upload_selftest 跑一遍，核对标签解析 / 文本内联 / 图片判定 / base64 / 10MB 截断。
"""

import os
import subprocess
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE_NAMES = ("upload_selftest.exe", "upload_selftest")
MUST_SAY = ("文本文件内容内联", "标签本身被替换", "图片进了 images", "PNG 被认成图片",
            "data URI", "base64 能往返", "截断到 10MB", "缺失文件如实报出")


def _walk_for_exe(base):
    for dirpath, _dirs, files in os.walk(base):
        for name in EXE_NAMES:
            if name in files:
                return os.path.join(dirpath, name)
    return None


def find_or_build():
    """找（或现编）upload_selftest —— 它调的正是主程序用的那套上传模块。"""
    rel = os.path.join(ROOT, "build", "release")
    for base in (rel, os.path.join(ROOT, "build", "debug")):
        if not os.path.isdir(base):
            continue
        hit = _walk_for_exe(base)
        if hit:
            return hit
    build_dir = os.path.join(rel, "cmake")
    if not os.path.isdir(build_dir):
        return None
    try:
        subprocess.run(["cmake", "--build", build_dir, "--config", "Release",
                        "--target", "upload_selftest"],
                       capture_output=True, timeout=900)
    except Exception as exc:
        print("FAIL 编 upload_selftest 失败：%s" % exc)
        return None
    return _walk_for_exe(rel)


def judge(text, returncode):
    """判定自测输出：返回 None 表示通过，否则返回原因（纯函数，供自证脚本复用）。"""
    if returncode != 0:
        return "进程异常退出 exit=%d\n%s" % (returncode, text[-800:])
    missing = [k for k in MUST_SAY if k not in text]
    if missing:
        return "自测没覆盖这些点：%s —— 闸门判定不全\n%s" % ("、".join(missing), text[-800:])
    if "FAIL" not in text:
        return "自测没有打印任何判定行：%s" % text[-400:]
    if "== upload_selftest: FAIL 0 ==" not in text:
        return "自测有失败项：\n%s" % text[-1200:]
    return None


def main():
    exe = find_or_build()
    if not exe:
        print("FAIL 拿不到 upload_selftest（没编出来）⇒ 无法验证上传附件链路")
        return 1
    try:
        got = subprocess.run([exe], capture_output=True, timeout=300)
    except Exception as exc:
        print("FAIL 起不来：%s" % exc)
        return 1
    text = (got.stdout or b"").decode("utf-8", "replace")
    why = judge(text, got.returncode)
    if why:
        print("FAIL %s" % why)
        return 1
    print("PASS 标签解析 / 文本内联 / 图片 base64 / 10MB 截断 / 缺失文件如实报出")
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())