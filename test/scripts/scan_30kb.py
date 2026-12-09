# -*- coding: utf-8 -*-
"""scan_30kb.py —— 30KB 单文件红线全量复扫（AGENTS.md 三·代码规则：单文件不得超过 30KB）。

为什么是永久测试：这条红线靠人记着就会被破（v1.16.0 那轮一口气有 4 个文件超限，
是事后才发现的）。本脚本把「自研代码文件逐个量大小」变成可一键跑的闸门。

口径：
  · 只扫**自研代码**目录（src / webui/src / webui/e2e / test/scripts / scripts / tools），
    第三方源码、设计稿（.md/.html/.json）、运行产物一律不算；
  · 阈值 30KB = 30720 字节（与 AGENTS.md 口径一致）。

跑法：python test/scripts/scan_30kb.py
退出码：0 = 全部合规；1 = 有超限文件。
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIM = 30720
ROOTS = ["src", "webui/src", "webui/e2e", "test/scripts", "scripts", "tools"]
SKIP_DIRS = {"node_modules", ".git", "dist", "tmp", "build", "__pycache__",
             "third_party", "logs", "_logs", "_run", "_run_bench", "storage_old"}
SKIP_EXT = {".md", ".yaml", ".yml", ".json", ".txt", ".png", ".jpg", ".jpeg", ".ico",
            ".db", ".db-shm", ".db-wal", ".svg", ".woff", ".woff2", ".ttf", ".eot",
            ".html", ".htm", ".css", ".map", ".lock", ".exe", ".dll", ".lib", ".pdb"}
SKIP_PATH_PARTS = ("_run", "_run_bench", "storage_old")


def scan():
    bad = []
    total = 0
    for root in ROOTS:
        base = os.path.join(ROOT, root)
        if not os.path.isdir(base):
            continue
        for dp, dn, fn in os.walk(base):
            dn[:] = [d for d in dn if d not in SKIP_DIRS]
            if any(part in SKIP_PATH_PARTS for part in dp.replace("\\", "/").split("/")):
                continue
            for f in fn:
                p = os.path.join(dp, f)
                if os.path.splitext(f)[1].lower() in SKIP_EXT:
                    continue
                try:
                    sz = os.path.getsize(p)
                except OSError:
                    continue
                total += 1
                if sz > LIM:
                    bad.append((sz, os.path.relpath(p, ROOT).replace("\\", "/")))
    return total, bad


def main():
    total, bad = scan()
    print("扫描自研代码文件 %d 个（排除 third_party / 设计稿 / 运行产物）" % total)
    if bad:
        for sz, p in sorted(bad, reverse=True):
            print("  [FAIL] %7d B  %s" % (sz, p))
        print("超限 %d 个" % len(bad))
        return 1
    # ⚠ 输出只用 ASCII 标记：Windows 控制台默认 GBK 代码页，U+2713(✓) 编码不了 ⇒
    #   print 直接抛 UnicodeEncodeError，整条闸门假红（本轮真踩过）。
    print("  [OK] all <= 30KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
