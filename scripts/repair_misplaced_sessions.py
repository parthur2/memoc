#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""repair_misplaced_sessions.py —— 把错落在「未指定项目库(pid=0)」的会话搬回它真正所属的项目库。

【背景】2026-10-28 的列名统一提交把 conversationlist.id 改成 conv_id，midware 适配层
(midware_storage_impl.h::fillSessionRow) 漏改，仍读旧列名 "id" ⇒ 取回 session_id=0
⇒ 上层 (session_store.cpp::reuseExistingSession) 判「会话不存在」⇒ 在 pid=0 库里按同一
conversationId 重建一行 ⇒ 真正跑起来的对话的消息/轮次/工具全部落进未指定项目库，
而项目自己的库里只剩一个空壳会话行。

【判定口径（严格）】
  只搬**同一个 conversationId 同时存在于 pid=0 库和某个项目库**的会话 ——
  这正是上面那条链路造出来的重复行，判定唯一、不靠猜。
  🔴 目标项目库里**没有**该会话行 ⇒ 不搬（那说明这个会话本来就不属于它，
     硬搬会把 inbox 里的会话全塞进某个项目）。

【本脚本做什么】
  1. 把 pid=0 那份的正文数据（messagelist / roundlist / toolcalls / subagentlist /
     oplogs / messagequeuelist）搬到项目库里对应会话行上。
  2. 会话行的 title / status / createtime / lastupdate / config 合并过去
     （cwd 例外：保留目标行的 —— 那是项目自己的路径）。
  3. 删掉 pid=0 库里的那份重复行（含其子行）。
  4. 目标项目在 registry.db 里**没有行**（孤儿库，如部署覆盖事故后丢失的注册行）时
     只报告、不搬动 —— 那份内容本来就该留在未指定项目库里。

【安全】默认 dry-run（只报告不落库）；--apply 才真正写；写前自动备份受影响的库文件；
全程 SQLite 事务，失败即回滚。

【用法】
  python scripts/repair_misplaced_sessions.py                 # dry-run 报告
  python scripts/repair_misplaced_sessions.py --apply         # 真搬
  python scripts/repair_misplaced_sessions.py --root <dir>    # 指定 storage.root
"""

import argparse
import glob
import json
import os
import shutil
import sqlite3
import sys
import time

# 子表：按 conv_id 关联会话行的表。
CHILD_TABLES = [
    "messagelist",
    "roundlist",
    "toolcalls",
    "subagentlist",
    "oplogs",
    "messagequeuelist",
]

# 每张子表的主键列（搬行时显式带上，避免 AUTOINCREMENT 重新编号导致引用错位）。
PK_OF = {
    "messagelist": "msg_id",
    "roundlist": "round_id",
    "toolcalls": "toolcall_id",
    "subagentlist": "subid",
    "oplogs": "oplog_id",
    "messagequeuelist": "msgqueue_id",
}


def con(path):
    c = sqlite3.connect(path)
    c.row_factory = sqlite3.Row
    return c


def table_exists(c, name):
    row = c.execute(
        "SELECT name FROM sqlite_master WHERE type='table' AND name=?", (name,)
    ).fetchone()
    return row is not None


def columns_of(c, name):
    if not table_exists(c, name):
        return []
    return [r[1] for r in c.execute(f"PRAGMA table_info({name})")]


def scan(root):
    """扫描所有 <root>/<wsId>/<pid>/project.db，返回每个库的会话表。"""
    out = []
    for db in sorted(glob.glob(os.path.join(root, "*", "*", "project.db"))):
        parts = db.replace("/", os.sep).split(os.sep)
        if len(parts) < 2:
            continue
        ws, pid = parts[-3], parts[-2]
        if not ws.isdigit() or not pid.isdigit():
            continue
        try:
            c = con(db)
            if not table_exists(c, "conversationlist"):
                c.close()
                continue
            cols = columns_of(c, "conversationlist")
            # 老库（列名统一之前建的、且从未被打开迁移过）用 id / convId ⇒ 不参与本次修复。
            if "conv_id" not in cols or "conversationId" not in cols:
                print(f"[跳过] {db} —— conversationlist 仍是旧列名结构（未被打开迁移过）")
                c.close()
                continue
            cids = {}
            for r in c.execute("SELECT * FROM conversationlist"):
                cids[r["conversationId"]] = {"row": dict(r), "conv_id": r["conv_id"]}
            c.close()
        except sqlite3.Error:
            continue
        out.append({"ws": int(ws), "pid": int(pid), "db": db, "cids": cids})
    return out


def registered_projects(root):
    reg = os.path.join(root, "registry.db")
    if not os.path.exists(reg):
        return {}
    c = con(reg)
    rows = {}
    for r in c.execute("SELECT project_id, workspace_id, path, display_name FROM projectlist"):
        rows[r["project_id"]] = dict(r)
    c.close()
    return rows


def count_child(c, table, conv_id):
    if not table_exists(c, table):
        return 0
    if "conv_id" not in columns_of(c, table):
        return 0
    return c.execute(
        f"SELECT COUNT(*) FROM {table} WHERE conv_id=?", (conv_id,)
    ).fetchone()[0]


def move_children(src, dst, src_conv, dst_conv):
    """把 src 库里 src_conv 的子表行搬到 dst 库的 dst_conv 上。返回搬动的行数。"""
    moved = 0
    for table in CHILD_TABLES:
        if not table_exists(src, table) or not table_exists(dst, table):
            continue
        src_cols = columns_of(src, table)
        dst_cols = columns_of(dst, table)
        if "conv_id" not in src_cols or "conv_id" not in dst_cols:
            continue
        common = [x for x in src_cols if x in dst_cols]
        if not common:
            continue
        rows = src.execute(
            f"SELECT {', '.join(common)} FROM {table} WHERE conv_id=?", (src_conv,)
        ).fetchall()
        if not rows:
            continue
        if dst.execute(f"SELECT COUNT(*) FROM {table} WHERE conv_id=?",
                       (dst_conv,)).fetchone()[0]:
            # 目标已有同会话的行（不该发生）⇒ 不搬，避免主键冲突。
            continue
        ph = ", ".join("?" for _ in common)
        cols = ", ".join(common)
        for r in rows:
            vals = [r[x] for x in common]
            vals[common.index("conv_id")] = dst_conv
            dst.execute(f"INSERT INTO {table} ({cols}) VALUES ({ph})", vals)
            moved += 1
    return moved


def merge_conv(dst, src_row, dst_conv, proj_path):
    """把源会话行的 title/status/createtime/lastupdate/config 合并到目标行。

    cwd 一律用 **registry.db 里该项目的 path**（权威来源）——
    目标行原本记的 cwd 是 app 写的**未转义反斜杠**的串（不是合法 JSON），解析不了；
    源行记的是默认工作目录（错落的产物）。两边都不能直接用 ⇒ 取项目自己的路径。
    """
    cfg = src_row["config"]
    try:
        obj = json.loads(cfg) if cfg else {}
    except (ValueError, TypeError):
        obj = {}
    if proj_path:
        obj["cwd"] = proj_path
    cfg = json.dumps(obj, ensure_ascii=False, separators=(",", ":"))
    dst.execute(
        "UPDATE conversationlist SET title=?, status=?, createtime=?, lastupdate=?, config=? "
        "WHERE conv_id=?",
        (
            src_row["title"],
            src_row["status"],
            src_row["createtime"],
            src_row["lastupdate"],
            cfg,
            dst_conv,
        ),
    )


def delete_source(src, src_conv):
    for table in CHILD_TABLES:
        if table_exists(src, table) and "conv_id" in columns_of(src, table):
            src.execute(f"DELETE FROM {table} WHERE conv_id=?", (src_conv,))
    src.execute("DELETE FROM conversationlist WHERE conv_id=?", (src_conv,))


def backup(files, root):
    stamp = time.strftime("%Y%m%d_%H%M%S")
    bak_dir = os.path.join(root, ".trash", f"repair_sessions_{stamp}")
    os.makedirs(bak_dir, exist_ok=True)
    for f in files:
        for suffix in ("", "-wal", "-shm"):
            p = f + suffix
            if os.path.exists(p):
                rel = os.path.relpath(p, root).replace(os.sep, "__")
                shutil.copy2(p, os.path.join(bak_dir, rel))
    print(f"[备份] 受影响的库已备份到 {bak_dir}")
    return bak_dir


def main():
    ap = argparse.ArgumentParser(description="把错落在未指定项目库的会话搬回项目库")
    ap.add_argument("--root", default=None, help="storage.root（默认按 exe 旁的 .memoc/workspace 找）")
    ap.add_argument("--apply", action="store_true", help="真落库（默认只报告）")
    args = ap.parse_args()

    root = args.root
    if not root:
        exe_dir = os.path.dirname(os.path.dirname(os.path.abspath(sys.argv[0])))
        cand = os.path.join(exe_dir, ".memoc", "workspace")
        root = cand if os.path.isdir(cand) else os.getcwd()
    root = os.path.abspath(root)
    if not os.path.isdir(root):
        print(f"[!] storage.root 不存在: {root}")
        return 2

    print(f"[根] {root}")
    print(f"[模式] {'落库(APPLY)' if args.apply else 'dry-run（只报告）'}")
    print()

    dbs = scan(root)
    regs = registered_projects(root)
    inbox = [d for d in dbs if d["pid"] == 0]
    proj = [d for d in dbs if d["pid"] != 0]

    plans = []
    for ib in inbox:
        for pb in proj:
            if pb["ws"] != ib["ws"]:
                continue
            for cid, src_row in ib["cids"].items():
                dst_row = pb["cids"].get(cid)
                if not dst_row:
                    continue
                src_c = con(ib["db"])
                dst_c = con(pb["db"])
                src_n = sum(count_child(src_c, t, src_row["conv_id"]) for t in CHILD_TABLES)
                dst_n = sum(count_child(dst_c, t, dst_row["conv_id"]) for t in CHILD_TABLES)
                src_c.close()
                dst_c.close()
                plans.append(
                    {
                        "cid": cid,
                        "inbox": ib,
                        "proj": pb,
                        "src_row": src_row,
                        "dst_row": dst_row,
                        "src_children": src_n,
                        "dst_children": dst_n,
                        "registered": pb["pid"] in regs,
                    }
                )

    if not plans:
        print("[结果] 没有发现错落的会话，无需修复。")
        return 0

    for p in plans:
        print("=" * 78)
        print(f"会话 conversationId = {p['cid']}")
        print(f"  错落源 : ws={p['inbox']['ws']} pid=0  conv_id={p['src_row']['conv_id']} "
              f"子行={p['src_children']}  ({p['inbox']['db']})")
        print(f"  目标   : ws={p['proj']['ws']} pid={p['proj']['pid']} conv_id={p['dst_row']['conv_id']} "
              f"子行={p['dst_children']}  ({p['proj']['db']})")
        if not p["registered"]:
            print(f"  ⚠ 目标项目 pid={p['proj']['pid']} 在 registry.db 里**没有注册行** ⇒ 只报告不搬。")
            print("    （这份内容本就该留在未指定项目库；代码修复后会被正确接住，不该强行搬。）")
        else:
            print(f"  ⇒ 将把 {p['src_children']} 行正文数据搬进目标库，并删掉源库里的重复会话行。")

    if not args.apply:
        print()
        print("[结果] dry-run 结束，未做任何改动（加 --apply 真落库）。")
        return 0

    touched = sorted({p["inbox"]["db"] for p in plans if p["registered"]} |
                     {p["proj"]["db"] for p in plans if p["registered"]})
    backup(touched, root)

    done = 0
    for p in plans:
        if not p["registered"]:
            continue
        src_c = con(p["inbox"]["db"])
        dst_c = con(p["proj"]["db"])
        try:
            src_c.execute("BEGIN")
            dst_c.execute("BEGIN")
            moved = move_children(src_c, dst_c, p["src_row"]["conv_id"], p["dst_row"]["conv_id"])
            proj_path = regs.get(p["proj"]["pid"], {}).get("path", "")
            merge_conv(dst_c, p["src_row"]["row"], p["dst_row"]["conv_id"], proj_path)
            delete_source(src_c, p["src_row"]["conv_id"])
            dst_c.commit()
            src_c.commit()
            done += 1
            print(f"[已搬] {p['cid']}：{moved} 行 → ws={p['proj']['ws']}/pid={p['proj']['pid']}")
        except Exception as e:
            src_c.rollback()
            dst_c.rollback()
            print(f"[失败] {p['cid']}: {e}（已回滚）")
        finally:
            src_c.close()
            dst_c.close()

    print()
    print(f"[结果] 实际搬动 {done} 个会话。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
