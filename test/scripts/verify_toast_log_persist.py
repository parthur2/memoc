#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_toast_log_persist.py —— 提示/事件日志（registry.db.toast_log）落库验证。

链路：产品代码（C++ selftest）真落库 → **直接查库**核对表结构与行 → CLI 只读查询
入口（agent_cli --toast-log）能读出同一行。

覆盖：
  1) toast_log 表真建在 registry.db 文件里（查 sqlite_master）
  2) 表列齐全（id/ts/source/category/level/message/extra）+ ts 索引存在
  3) 落库行字段完整（source/category/level/message/extra/ts）
  4) C++ selftest 全部用例通过（写/读/分类过滤/limit/count/trim/老库自动补表）
  5) CLI 只读查询能读出该行，且 --category 过滤生效

前置：build/release/cmake 构建树已 configure（脚本会在产物缺失时现编 selftest）。
用法：python test/scripts/verify_toast_log_persist.py
"""
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD_TREE = os.path.join(ROOT, "build", "release", "cmake")
SELF_TEST = os.path.join(BUILD_TREE, "Release", "toast_log_persist_test.exe")
# agent_cli 优先取构建树里那份（最新编出来的）；交付目录那份是 build.ps1 部署后的副本（可能更旧）。
CLI_CANDIDATES = [
    os.path.join(BUILD_TREE, "Release", "agent_cli.exe"),
    os.path.join(ROOT, "build", "release", "agent_cli.exe"),
]
CLI = ""

failures = []


def sys_out(text):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    print(text)


def check(ok, name, detail=""):
    sys_out(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def ensure_self_test():
    """selftest 产物缺失时就地现编（拿不到真产物就报红，不静默放行）。"""
    if os.path.exists(SELF_TEST):
        return True
    if not os.path.isdir(BUILD_TREE):
        sys_out(f"FAIL 构建树缺失：{BUILD_TREE} —— 先跑 scripts\\build.ps1")
        return False
    sys_out(f"[..] 现编 selftest：{SELF_TEST}")
    p = subprocess.run(["cmake", "--build", BUILD_TREE, "--config", "Release",
                        "--target", "toast_log_persist_test"],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    if p.returncode != 0 or not os.path.exists(SELF_TEST):
        sys_out("FAIL selftest 编译失败：" + (p.stdout or "")[-800:])
        return False
    return True


def run_self_test(storage):
    """跑落库 selftest，返回 (rc, stdout)。"""
    p = subprocess.run([SELF_TEST, storage], capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=120)
    return p.returncode, (p.stdout or "") + (p.stderr or "")


def table_columns(conn, table):
    """返回表的列名列表（表不存在 = 空列表）。"""
    return [r[1] for r in conn.execute(f'PRAGMA table_info("{table}")').fetchall()]


def find_cli():
    """挑一份可用的 agent_cli（优先构建树里最新那份）。"""
    for path in CLI_CANDIDATES:
        if os.path.exists(path):
            return path
    return ""


def main():
    global CLI
    if not ensure_self_test():
        return 1
    CLI = find_cli()
    if not CLI:
        sys_out("FAIL 找不到 agent_cli.exe —— 先跑 scripts\\build.ps1")
        return 1

    base = tempfile.mkdtemp(prefix="memoc_toast_")
    storage = os.path.join(base, "storage")
    os.makedirs(storage)
    try:
        # ---- 1) 产品代码落库（selftest 全用例）----
        rc, out = run_self_test(storage)
        check(rc == 0, "selftest 退出码 0", f"rc={rc}")
        check("[FAIL]" not in out, "selftest 无失败用例", out[-600:])
        check("Total:" in out, "selftest 出了统计", out[-200:])

        # ---- 2) 表真在 registry.db 文件里 ----
        db = os.path.join(storage, "registry.db")
        check(os.path.exists(db), "registry.db 文件已生成", db)
        if not os.path.exists(db):
            return 1
        conn = sqlite3.connect(db)
        try:
            names = [r[0] for r in conn.execute(
                "SELECT name FROM sqlite_master WHERE type='table'").fetchall()]
            check("toast_log" in names, "toast_log 表已建", str(names))
            cols = table_columns(conn, "toast_log")
            for c in ("id", "ts", "source", "category", "level", "message", "extra"):
                check(c in cols, f"列 {c} 存在", str(cols))
            idx = [r[0] for r in conn.execute(
                "SELECT name FROM sqlite_master WHERE type='index' AND tbl_name='toast_log'").fetchall()]
            check("idx_toast_log_ts" in idx, "ts 索引存在", str(idx))
            ver = conn.execute("SELECT v FROM meta WHERE k='schema_version'").fetchone()
            check(ver and ver[0] == "7", "schema_version = 7", str(ver))
            cap = conn.execute("SELECT val FROM base_config "
                               "WHERE keypath='ui.toast_log' AND keyname='max_rows'").fetchone()
            check(cap and cap[0].isdigit() and int(cap[0]) > 0,
                  "容量上限配置项存在且为正整数", str(cap))

            rows = conn.execute(
                "SELECT id, ts, source, category, level, message, extra "
                "FROM toast_log ORDER BY id").fetchall()
            check(len(rows) >= 1, "落库行存在", str(len(rows)))
            last = rows[-1] if rows else None
            check(last and last[2] in ("ui", "render", "cli") and last[3]
                  and last[4] in ("info", "warn", "error") and last[5] and last[1] > 0,
                  "落库行字段完整", str(last))
            last_msg = last[5] if last else ""
            last_cat = last[3] if last else ""
        finally:
            conn.close()

        # ---- 3) 新库种子：容量上限默认 10000（base_config.ui.toast_log.max_rows）----
        fresh = os.path.join(base, "fresh_storage")
        os.makedirs(fresh)
        p = subprocess.run([CLI, "--storage", fresh, "--cfg-table", "base",
                            "--cfg-list", "ui.toast_log"],
                           capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=60)
        check(p.returncode == 0 and "max_rows = 10000" in p.stdout,
              "新库种下容量上限默认 10000（base_config）", (p.stdout or p.stderr or "")[:200])

        # ---- 4) CLI 只读查询入口 ----
        p = subprocess.run([CLI, "--storage", storage, "--toast-log"],
                           capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=60)
        check(p.returncode == 0, "agent_cli --toast-log 退出码 0",
              f"rc={p.returncode} err={(p.stderr or '')[:160]}")
        check(bool(last_msg) and last_msg in p.stdout, "CLI 读回落库行", (p.stdout or "")[:200])
        p = subprocess.run([CLI, "--storage", storage, "--toast-log", "--category", last_cat],
                           capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=60)
        check(p.returncode == 0 and last_msg in p.stdout,
              "CLI --category 过滤生效", (p.stdout or "")[:200])
    finally:
        shutil.rmtree(base, ignore_errors=True)

    sys_out("")
    sys_out("ALL PASS" if not failures else "HAS FAILURE: " + ", ".join(failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
