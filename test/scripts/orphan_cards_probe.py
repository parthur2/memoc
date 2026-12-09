# -*- coding: utf-8 -*-
"""orphan_cards_probe —— 全库复算对话区的「孤儿工具卡」（2026-10-24 用户报障的定论工具）。

用户报障：对话末尾「更早轮次 共 N 条」里的工具卡，跟实际 roundlist 内容完全对不上。
本脚本按**前端真实口径**复算一遍，回答两件事：
  ① 是不是**数据错位**（工具卡的轮号对不上 roundlist 的轮号 ⇒ 跨会话串数据 / 编号错位）；
  ② 是不是**口径错配**（工具卡全量回灌 vs 消息历史只加载最近 N 轮 ⇒ 早于加载窗口的轮次
     没有可挂的轮块 ⇒ 全成「孤儿」堆在末尾）。

前端口径（改一处就要同步改这里）：
  · 工具卡轮号 = toolcalls.roundid（会话累计轮号）；
  · 消息轮块轮号 = roundlist 的**有效轮号** conv_round（round_no>0 取之，否则会话内同 subid 的行序）；
  · 消息轮块只覆盖**已加载的轮次** —— load_session_history 一页取 ceil(max_msgs/2) 行
    （max_msgs = ui.history_page_size，默认 5 ⇒ 3 轮），更早的靠顶部翻页加载；
  · 「孤儿」= 工具卡轮号不在已加载轮块的轮号集合里 ⇒ 前端把它们堆进「更早轮次」块。

用法：
  python test/scripts/orphan_cards_probe.py [--workspace <目录>] [--top N]

默认扫描 build/release/.memoc/workspace 下所有 project.db（**只读**，不改任何库）。
输出**纯 ASCII**（Windows 控制台 GBK ⇒ 中文/符号会抛 UnicodeEncodeError）。
"""
import argparse
import glob
import os
import sqlite3

DEFAULT_WORKSPACE = os.path.join(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
    "build", "release", ".memoc", "workspace")


def conv_round_sql():
    """roundlist 的有效轮号（与 storage 层 RoundModel::listByMessageIds 同一口径）。"""
    return (
        "CASE WHEN r.round_no > 0 THEN r.round_no ELSE "
        "(SELECT COUNT(*) FROM roundlist x "
        " WHERE x.conv_id=r.conv_id AND x.subid=r.subid AND x.round_id<=r.round_id) END")


def probe(db_path, page_rows=3):
    """复算一个 project.db 里每个会话的孤儿情况。"""
    con = sqlite3.connect(db_path)
    con.row_factory = sqlite3.Row
    out = []
    try:
        for conv in con.execute("SELECT conv_id, conversationId FROM conversationlist ORDER BY conv_id"):
            cid = conv["id"]
            msgs = con.execute(
                "SELECT msg_id FROM messagelist WHERE conv_id=? ORDER BY msg_id", (cid,)).fetchall()
            if not msgs:
                continue
            # 前端一页只加载最近 page_rows 轮（= ceil(history_page_size/2)）
            page_ids = [m["id"] for m in msgs[-page_rows:]]
            marks = ",".join("?" for _ in page_ids)
            covered = set()
            for r in con.execute(
                    "SELECT %s AS conv_round FROM roundlist r "
                    "WHERE r.msg_id IN (%s)" % (conv_round_sql(), marks),
                    page_ids):
                covered.add(r["conv_round"])
            tools = con.execute(
                "SELECT toolcall_id, roundid FROM toolcalls WHERE conv_id=? ORDER BY toolcall_id", (cid,)).fetchall()
            feed_rounds = set(t["roundid"] for t in tools)
            orphans = sorted(feed_rounds - covered)
            out.append({
                "db": os.path.basename(os.path.dirname(db_path)),
                "conv": cid,
                "key": str(conv["conversationId"])[:12],
                "turns": len(msgs),
                "rounds": len(covered),
                "tools": len(tools),
                "orphan_tools": sum(1 for t in tools if t["roundid"] not in covered),
                "orphan_rounds": len(orphans),
            })
    finally:
        con.close()
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--workspace", default=DEFAULT_WORKSPACE)
    ap.add_argument("--top", type=int, default=10)
    args = ap.parse_args()

    dbs = sorted(glob.glob(os.path.join(args.workspace, "**", "project.db"), recursive=True))
    if not dbs:
        print("[SKIP] no project.db under %s" % args.workspace)
        return 0
    rows = []
    for d in dbs:
        rows.extend(probe(d))
    if not rows:
        print("[SKIP] no conversation with messages")
        return 0

    bad = [r for r in rows if r["orphan_rounds"] > 0]
    print("DBs=%d  conversations=%d  with_orphans=%d" % (len(dbs), len(rows), len(bad)))
    print("")
    print("%-4s %-6s %-14s %6s %7s %6s %8s %8s" % (
        "db", "conv", "key", "turns", "rounds", "tools", "orphTool", "orphRnd"))
    for r in sorted(rows, key=lambda x: (-x["orphan_rounds"], -x["orphan_tools"]))[:args.top]:
        print("%-4s %-6s %-14s %6d %7d %6d %8d %8d" % (
            r["db"], r["conv"], r["key"], r["turns"], r["rounds"], r["tools"],
            r["orphan_tools"], r["orphan_rounds"]))
    print("")
    if not bad:
        print("VERDICT: no orphan in any conversation")
        print("  => tool round ids match the loaded round blocks exactly")
        print("  => the 'earlier rounds' block is a LOADING-WINDOW effect, not data corruption")
    else:
        print("VERDICT: %d conversation(s) have orphan tool cards" % len(bad))
        print("  => check those rows: orphan round ids may be from another conversation")
        print("     (cross-session leak) or from a different numbering scheme")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
