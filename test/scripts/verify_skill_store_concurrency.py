"""verify_skill_store_concurrency.py — 技能索引并发闸门（进程不崩 + 清单不串）。

为什么要有这道闸门：{skills_block} 每轮、每条 Agent 线程都要取一次技能清单，子 Agent 各自起
线程 ⇒ 多线程同时进 SkillStore 是常态。旧实现无锁改 vector，真机炸成
memoc.exe+0x22B82C 写访问冲突（2026-11-03 08:39:04 的转储）。这里编出
skill_store_concurrency_test 连跑数遍：进程崩 / 清单条目数不对 / 新装技能没被感知都算红。
"""

import os
import subprocess
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE_NAMES = ("skill_store_concurrency_test.exe", "skill_store_concurrency_test")
ROUNDS = 3


def _walk_for_exe(base):
    for dirpath, _dirs, files in os.walk(base):
        for name in EXE_NAMES:
            if name in files:
                return os.path.join(dirpath, name)
    return None


def find_or_build():
    """找（或现编）skill_store_concurrency_test —— 它才是真正开多线程撞索引的那个。"""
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
                        "--target", "skill_store_concurrency_test"],
                       capture_output=True, timeout=900)
    except Exception as exc:
        print("FAIL 编 skill_store_concurrency_test 失败：%s" % exc)
        return None
    return _walk_for_exe(rel)


def run_once(exe, index):
    """跑一遍并发自测；返回 None 表示通过，否则返回失败原因。"""
    try:
        got = subprocess.run([exe], capture_output=True, timeout=300)
    except Exception as exc:
        return "第 %d 遍起不来：%s" % (index, exc)
    text = (got.stdout or b"").decode("utf-8", "replace").strip()
    if got.returncode != 0:
        return "第 %d 遍进程异常退出 exit=%d（并发下索引被写坏）\n%s" % (
            index, got.returncode, text[-800:])
    if "PASS" not in text:
        return "第 %d 遍没有打印 PASS：%s" % (index, text[-400:])
    return None


def main():
    exe = find_or_build()
    if not exe:
        print("FAIL 拿不到 skill_store_concurrency_test（没编出来）⇒ 无法验证并发安全")
        return 1
    problems = []
    for i in range(1, ROUNDS + 1):
        why = run_once(exe, i)
        if why:
            problems.append(why)
    if problems:
        for why in problems:
            print("FAIL %s" % why)
        return 1
    print("PASS skill_store 并发取清单 %d 遍均无崩溃、条目数一致" % ROUNDS)
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())