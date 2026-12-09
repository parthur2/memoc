#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_cli_config.py —— agent_cli 配置写入通道的端到端验证。

链路：真 `build/release/agent_cli.exe` 执行 --cfg-* 子命令 → 真写 registry.db →
**直接查库**核对落库行（不靠 CLI 回显自证）。

覆盖：
  1) --cfg-list 能看到种子配置（说明「有配置」≠「已落库」这条闸门成立）
  2) --cfg-set 写一条 → 查库确认 val 落库
  3) --cfg-get 读回 → 与写进去的值一致
  4) **用户改过的值不被种子覆盖**（每次 CLI 调用都会 open → 跑一次种子）
  5) --cfg-set-json（JSON 文件）批量写 → 逐项查库核对
  6) --cfg-list 按前缀列 → 只列命中的
  7) --cfg-del 删一条 → 查库确认行真的没了
  8) --cfg-get 不存在的键 → 非 0 退出码 + 明确报错
  9) --cfg-table base 写进 base_config、**不进** agent_config
 10) 删掉带种子默认值的项 → 下次开库恢复默认值（INSERT OR IGNORE 的既定语义）

前置：build/release/agent_cli.exe 已构建（scripts\\buildall.bat）。
用法：python test/scripts/verify_cli_config.py
"""
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")

failures = []


def sys_out(text):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    print(text)


def check(ok, name, detail=""):
    sys_out(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""))
    if not ok:
        failures.append(name)


def run(storage, *args, timeout=60):
    """跑一次 agent_cli 的配置子命令，返回 (rc, stdout, stderr)。"""
    p = subprocess.run([EXE, "--storage", storage] + list(args), capture_output=True,
                       text=True, encoding="utf-8", errors="replace", timeout=timeout)
    return p.returncode, p.stdout, p.stderr


def preflight():
    """先确认交付 exe 支持配置子命令 —— 旧 exe 会把 --cfg-* 当聊天内容跑对话（会卡住）。"""
    tmp = tempfile.mkdtemp(prefix="memoc_cfg_pre_")
    try:
        p = subprocess.run([EXE, "--storage", tmp, "--cfg-list", "agent.tool.web"],
                           capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=30)
        if p.returncode != 0 or "agent.tool.web.enabled" not in p.stdout:
            sys_out("FAIL 交付 exe 不支持配置子命令（多半是旧版）—— 先跑 scripts\\buildall.bat")
            sys_out("     stdout=" + p.stdout[:200].replace("\n", " | "))
            sys_out("     stderr=" + p.stderr[:200].replace("\n", " | "))
            return False
    except subprocess.TimeoutExpired:
        sys_out("FAIL 交付 exe 跑 --cfg-list 超时 —— 旧 exe 把它当聊天内容了，先跑 scripts\\buildall.bat")
        return False
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return True


def read_rows(storage, table, keypath=None, keyname=None):
    """直接查 registry.db 的配置表，返回 [(keypath, keyname, val)]。"""
    db = os.path.join(storage, "registry.db")
    if not os.path.exists(db):
        return []
    conn = sqlite3.connect(db)
    try:
        sql = f'SELECT keypath, keyname, val FROM "{table}"'
        args = []
        where = []
        if keypath is not None:
            where.append("keypath = ?")
            args.append(keypath)
        if keyname is not None:
            where.append("keyname = ?")
            args.append(keyname)
        if where:
            sql += " WHERE " + " AND ".join(where)
        return [tuple(r) for r in conn.execute(sql, args).fetchall()]
    finally:
        conn.close()


def main():
    if not os.path.exists(EXE):
        sys_out(f"FAIL 交付产物缺失：{EXE} —— 请先跑 scripts\\buildall.bat")
        return 1
    check(True, "交付产物齐全（agent_cli.exe）")
    if not preflight():
        return 1

    base = tempfile.mkdtemp(prefix="memoc_cfg_")
    storage = os.path.join(base, "storage")
    os.makedirs(storage)

    # ---- 1) 种子配置已落库 ----
    rc, out, err = run(storage, "--cfg-list", "agent.tool.web")
    check(rc == 0, "--cfg-list 退出码 0", f"rc={rc} err={err[:120]}")
    check("agent.tool.web.enabled = 1" in out, "种子配置在库里（enabled=1）",
          out[:200].replace("\n", " | "))
    check("agent.tool.web.engine.bing.endpoint" in out, "预置引擎配置也在库里")
    rows = read_rows(storage, "agent_config", "agent.tool.web", "enabled")
    check(rows and rows[0][2] == "1", "enabled 真落库到 agent_config", str(rows))

    # ---- 2) 写一条 ----
    rc, out, err = run(storage, "--cfg-set", "agent.tool.web", "default_engine", "baidu")
    check(rc == 0, "--cfg-set 退出码 0", f"rc={rc} err={err[:120]}")
    rows = read_rows(storage, "agent_config", "agent.tool.web", "default_engine")
    check(rows and rows[0][2] == "baidu", "改过的值真落库", str(rows))

    # ---- 3) 读回 ----
    rc, out, err = run(storage, "--cfg-get", "agent.tool.web", "default_engine")
    check(rc == 0 and out.strip() == "baidu", "--cfg-get 读回一致",
          f"rc={rc} out={out.strip()!r}")

    # ---- 4) 用户改过的值不被种子覆盖（本次调用内部又跑了一次种子）----
    rc, out, err = run(storage, "--cfg-get", "agent.tool.web", "default_engine")
    check(rc == 0 and out.strip() == "baidu", "改过的值不被种子覆盖",
          f"out={out.strip()!r}")

    # ---- 5) 批量写（JSON 文件）----
    engine = "mysearch"
    kp = f"agent.tool.web.engine.{engine}"
    payload = {
        "type": "rss",
        "endpoint": "https://example.invalid/search?q={query}&count={count}",
        "count_param": "count",
    }
    jf = os.path.join(base, "engine.json")
    with open(jf, "w", encoding="utf-8") as f:
        json.dump(payload, f, ensure_ascii=False)
    rc, out, err = run(storage, "--cfg-set-json", kp, jf)
    check(rc == 0, "--cfg-set-json 退出码 0", f"rc={rc} err={err[:160]}")
    got = dict((k, v) for _, k, v in read_rows(storage, "agent_config", kp))
    check(got == payload, "批量写的每一项都真落库", str(got))

    # ---- 6) 按前缀列 ----
    rc, out, err = run(storage, "--cfg-list", kp)
    check(rc == 0 and out.count("\n") == 3, "--cfg-list 按前缀只列命中的 3 条",
          f"rc={rc} out={out!r}")
    check("agent.tool.web.engine.bing" not in out, "前缀过滤没漏别的引擎")

    # ---- 6b) 内联 JSON（调用方保留引号时）+ 数字值 ----
    rc, out, err = run(storage, "--cfg-set-json", kp, '{"max_results": 10, "type": "json"}')
    check(rc == 0, "内联 JSON 写入退出码 0", f"rc={rc} err={err[:160]}")
    got = dict((k, v) for _, k, v in read_rows(storage, "agent_config", kp))
    check(got.get("max_results") == "10", "JSON 数字写成整数（不是 1e+01）", str(got))
    check(got.get("type") == "json", "JSON 字符串原样写入", str(got))
    rc, out, err = run(storage, "--cfg-set-json", kp, "not-json")
    check(rc != 0 and "JSON" in err, "非法 JSON 报错并指出是 JSON 问题", err.strip()[:120])

    # ---- 7) 删一条 ----
    rc, out, err = run(storage, "--cfg-del", kp, "count_param")
    check(rc == 0, "--cfg-del 退出码 0", f"rc={rc} err={err[:120]}")
    rows = read_rows(storage, "agent_config", kp, "count_param")
    check(not rows, "删掉的行真没了（查库为空）", str(rows))

    # ---- 8) 读不存在的键 ----
    rc, out, err = run(storage, "--cfg-get", kp, "count_param")
    check(rc != 0, "读不存在的键返回非 0", f"rc={rc}")
    check("配置不存在" in err, "报错说清是「配置不存在」", err.strip()[:120])

    # ---- 9) base 表与 agent 表互不串 ----
    rc, out, err = run(storage, "--cfg-table", "base", "--cfg-set", "base.demo", "key", "hello")
    check(rc == 0, "--cfg-table base 写成功", f"rc={rc} err={err[:120]}")
    rows = read_rows(storage, "base_config", "base.demo", "key")
    check(rows and rows[0][2] == "hello", "写进了 base_config", str(rows))
    rows = read_rows(storage, "agent_config", "base.demo", "key")
    check(not rows, "同一个键没混进 agent_config", str(rows))

    # ---- 10) 删掉带种子默认值的项 → 下次开库恢复默认值 ----
    rc, out, err = run(storage, "--cfg-del", "agent.tool.web", "max_results")
    check(rc == 0, "删种子项退出码 0", f"rc={rc} err={err[:120]}")
    rc, out, err = run(storage, "--cfg-get", "agent.tool.web", "max_results")
    check(rc == 0 and out.strip() == "5", "种子项删除后恢复默认值（INSERT OR IGNORE 语义）",
          f"out={out.strip()!r}")

    shutil.rmtree(base, ignore_errors=True)
    sys_out("")
    sys_out("ALL PASS" if not failures else "HAS FAILURE: " + ", ".join(failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
