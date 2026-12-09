"""verify_crash_seh.py — SEH 崩溃落盘闸门（未处理异常必须留下异常码与命中地址）。

为什么要有这道闸门：主程序原先只挂 std::set_terminate，只抓 C++ 异常；访问冲突 / 堆破坏 /
fail-fast 这类结构化异常不走 terminate ⇒ 崩了盘上什么都没有（2026-11-03 那次就靠 crashpad
的 dump 才查出来）。现在 src/utils/crash_seh.h 装了 SetUnhandledExceptionFilter，这道闸门做两件事：
①函数级 —— 喂构造的异常记录，核对它把 code / addr / info 写进 memoc_crash.txt 且只写一条；
②真崩级 —— --live 模式真写 0 地址触发 AV，核对走系统分发后仍然落盘（证明真崩时它真会被调用）。
"""

import os
import subprocess
import sys
import tempfile

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE_NAMES = ("crash_seh_selftest.exe", "crash_seh_selftest")
MUST_SAY = ("异常码", "命中地址", "异常参数", "交棒", "不重复刷盘")
AV_CODE = 0xC0000005


def _walk_for_exe(base):
    for dirpath, _dirs, files in os.walk(base):
        for name in EXE_NAMES:
            if name in files:
                return os.path.join(dirpath, name)
    return None


def find_or_build():
    """找（或现编）crash_seh_selftest —— 它调的正是主程序用的那个过滤器。"""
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
                        "--target", "crash_seh_selftest"],
                       capture_output=True, timeout=900)
    except Exception as exc:
        print("FAIL 编 crash_seh_selftest 失败：%s" % exc)
        return None
    return _walk_for_exe(rel)


def judge(text, returncode):
    """函数级判定：返回 None 表示通过，否则返回原因（纯函数，供自证脚本复用）。"""
    if returncode != 0:
        return "进程异常退出 exit=%d（过滤器自己崩了）\n%s" % (returncode, text[-800:])
    missing = [k for k in MUST_SAY if k not in text]
    if missing:
        return "自测没覆盖这些点：%s —— 闸门判定不全\n%s" % ("、".join(missing), text[-800:])
    if "FAIL" not in text:
        return "自测没有打印任何判定行：%s" % text[-400:]
    if "== crash_seh_selftest: FAIL 0 ==" not in text:
        return "自测有失败项：\n%s" % text[-1200:]
    return None


def judge_live(returncode, written):
    """真崩级判定：进程必须以 0xC0000005 退出，且盘上确实留下了那次的 SEH 记录。"""
    if (returncode & 0xFFFFFFFF) != AV_CODE:
        return "真崩模式没有以 0xC0000005 退出（exit=%d）⇒ 没有走到未处理异常路径" % returncode
    if "[seh] code=0xC0000005" not in written:
        return "真崩了但盘上没有 [seh] 记录 ⇒ 崩溃时过滤器没被调用\n%s" % written[-800:]
    return None


def run_unit(exe):
    """函数级：跑一遍落盘自测；返回 None 表示通过，否则返回失败原因。"""
    with tempfile.TemporaryDirectory() as tmp:
        try:
            got = subprocess.run([exe], capture_output=True, timeout=180, cwd=tmp)
        except Exception as exc:
            return "起不来：%s" % exc
        text = (got.stdout or b"").decode("utf-8", "replace")
        return judge(text, got.returncode)


def run_live(exe):
    """真崩级：真写 0 地址；返回 None 表示通过，否则返回失败原因。"""
    with tempfile.TemporaryDirectory() as tmp:
        try:
            got = subprocess.run([exe, "--live"], capture_output=True, timeout=180, cwd=tmp)
        except Exception as exc:
            return "起不来：%s" % exc
        path = os.path.join(tmp, "memoc_crash.txt")
        written = ""
        if os.path.isfile(path):
            with open(path, "r", encoding="utf-8", errors="replace") as f:
                written = f.read()
        return judge_live(got.returncode, written)


def main():
    exe = find_or_build()
    if not exe:
        print("FAIL 拿不到 crash_seh_selftest（没编出来）⇒ 无法验证未处理异常会落盘")
        return 1
    for label, why in (("函数级", run_unit(exe)), ("真崩级", run_live(exe))):
        if why:
            print("FAIL [%s] %s" % (label, why))
            return 1
    print("PASS 函数级：异常码 / 命中地址 / 参数 / 交棒 / 不重复写 都对")
    print("PASS 真崩级：真写 0 地址触发 AV，走系统分发后仍然落盘")
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())