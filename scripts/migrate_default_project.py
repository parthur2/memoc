#!/usr/bin/env python3
# migrate_default_project.py —— 一次性存量迁移：把「default 项目」的会话并入「未指定项目」(pid=0)。
# 用法：py -3 scripts\migrate_default_project.py [--root <storage_root>] [--apply]
# 默认干跑（只打印计划）；--apply 才真改。幂等：迁完再跑是 no-op。
import argparse
import os
import shutil
import sqlite3
import sys
import time

# 6 张会话表：表名 / 主键列 / 父引用列（父列 → 映射桶 / 缺失时的策略）
# 🔴 列名口径：全库统一「表名_字段名」风格（conv_id / msg_id / round_id / toolcall_id…）。
SESSION_TABLES = (
    ("conversationlist", "conv_id", ()),
    ("messagelist", "msg_id", (("conv_id", "conv", "skip"),)),
    ("subagentlist", "subid", (("conv_id", "conv", "skip"),)),
    ("roundlist", "round_id", (("conv_id", "conv", "skip"),
                               ("msg_id", "msg", "skip"),
                               ("subid", "sub", "zero"))),
    ("toolcalls", "toolcall_id", (("conv_id", "conv", "skip"),
                                  ("msg_id", "msg", "skip"),
                                  ("roundid", "round", "skip"))),
    ("oplogs", "oplog_id", (("conv_id", "conv", "skip"),
                             ("msg_id", "msg", "skip"),
                             ("roundid", "round", "skip"))),
)


def parse_args():
    p = argparse.ArgumentParser(description="迁移 default 项目 → 未指定项目(pid=0)")
    p.add_argument("--root", default=os.path.join("build", "release", ".memoc", "workspace"),
                   help="存储根目录（默认 build/release/.memoc/workspace）")
    p.add_argument("--apply", action="store_true", help="真改（默认干跑）")
    return p.parse_args()


def connect(path, readonly=False):
    if readonly:
        con = sqlite3.connect("file:%s?mode=ro" % path.replace("\\", "/"), uri=True)
    else:
        con = sqlite3.connect(path)
    con.text_factory = lambda b: b.decode("utf-8", "replace")
    return con


def has_table(con, name):
    r = con.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", (name,)).fetchone()
    return r is not None


def table_cols(con, name):
    return [r[1] for r in con.execute("PRAGMA table_info(%s)" % name)]


def find_default_projects(reg):
    """projectlist 里 display_name='default' 且路径叶子也是 default 的行 = app 自动生成的那个。"""
    if not has_table(reg, "projectlist"):
        return []
    rows = reg.execute(
        "SELECT project_id, workspace_id, path, display_name FROM projectlist "
        "WHERE display_name='default' ORDER BY project_id").fetchall()
    out = []
    for pid, ws, path, name in rows:
        leaf = path.replace("\\", "/").rstrip("/").rsplit("/", 1)[-1].lower()
        if leaf == "default":
            out.append((pid, ws, path, name))
    return out


def rewrite_project_id(con, old_pid, new_pid):
    """整库就位场景：id 不变，只把 project_id 改写掉。"""
    changed = {}
    for table, _idcol, _parents in SESSION_TABLES:
        if not has_table(con, table):
            continue
        cur = con.execute("UPDATE %s SET project_id=? WHERE project_id=?" % table,
                          (new_pid, old_pid))
        changed[table] = cur.rowcount
    if has_table(con, "project"):
        con.execute("UPDATE project SET project_id=?, display_name='未指定项目' WHERE project_id=?",
                    (new_pid, old_pid))
    con.commit()
    return changed


def copy_project_row(src, dst, old_pid, new_pid, display_name):
    """把源库的 project 行搬到目标库（pid 改写 + 显示名统一）。"""
    if not (has_table(src, "project") and has_table(dst, "project")):
        return "skip(no-table)"
    if dst.execute("SELECT 1 FROM project WHERE project_id=?", (new_pid,)).fetchone():
        return "already"
    row = src.execute("SELECT path, session_count, last_update_at, created_at, schema_version "
                      "FROM project WHERE project_id=?", (old_pid,)).fetchone()
    if not row:
        return "no-row"
    dst.execute("INSERT INTO project (project_id, path, display_name, session_count, "
                "last_update_at, created_at, schema_version) VALUES (?,?,?,?,?,?,?)",
                (new_pid, row[0], display_name, row[1], row[2], row[3], row[4]))
    return "inserted"


def merge_one_table(src, dst, table, idcol, parents, old_pid, new_pid, maps, stats):
    """搬一张表：主键重映射 + 父引用重映射 + project_id 改写。"""
    if not (has_table(src, table) and has_table(dst, table)):
        stats[table] = "skip(no-table)"
        return
    if "project_id" not in table_cols(src, table):
        stats[table] = "skip(no-project_id)"
        return
    dcols = set(table_cols(dst, table))
    scols = table_cols(src, table)
    rows = src.execute("SELECT * FROM %s WHERE project_id=?" % table, (old_pid,)).fetchall()
    ins = skipped = 0
    for row in rows:
        rec = dict(zip(scols, row))
        for col, bucket, policy in parents:
            old_ref = rec.get(col) or 0
            new_ref = maps[bucket].get(old_ref)
            if old_ref and new_ref is None:
                if policy == "skip":
                    skipped += 1
                    break
                rec[col] = 0
                continue
            rec[col] = new_ref if new_ref is not None else 0
        else:
            rec["project_id"] = new_pid
            if table == "conversationlist":
                dup = dst.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?",
                                  (rec.get("conversationId"),)).fetchone()
                if dup:
                    maps["conv"][rec[idcol]] = dup[0]
                    skipped += 1
                    continue
            use = [c for c in scols if c in dcols and c != idcol]
            vals = [rec[c] for c in use]
            cur = dst.execute("INSERT INTO %s (%s) VALUES (%s)"
                              % (table, ",".join(use), ",".join("?" * len(use))), vals)
            bucket = {"conversationlist": "conv", "messagelist": "msg",
                      "subagentlist": "sub", "roundlist": "round"}.get(table)
            if bucket:
                maps[bucket][rec[idcol]] = cur.lastrowid
            ins += 1
    dst.commit()
    stats[table] = "+%d" % ins if not skipped else "+%d (skip %d)" % (ins, skipped)


def merge_project_db(src_path, dst_path, old_pid, new_pid, display_name):
    """把源 project.db 的会话并进目标 project.db（目标不存在 ⇒ 整库就位，id 不变）。"""
    stats = {}
    if not os.path.exists(dst_path):
        os.makedirs(os.path.dirname(dst_path), exist_ok=True)
        shutil.copy2(src_path, dst_path)
        con = connect(dst_path)
        stats = rewrite_project_id(con, old_pid, new_pid)
        con.close()
        return "copied-whole", stats
    src = connect(src_path, readonly=True)
    dst = connect(dst_path)
    maps = {"conv": {}, "msg": {}, "sub": {}, "round": {}}
    for table, idcol, parents in SESSION_TABLES:
        merge_one_table(src, dst, table, idcol, parents, old_pid, new_pid, maps, stats)
    stats["project"] = copy_project_row(src, dst, old_pid, new_pid, display_name)
    dst.commit()   # 🔴 不提交的话 close() 会把 project 行的 INSERT 回滚掉
    src.close()
    dst.close()
    return "merged", stats


def move_to_trash(trash_root, src_dir, tag):
    """移入 .trash（不硬删，出问题可回滚）。被占用时返回 None，不中断整体流程。"""
    os.makedirs(trash_root, exist_ok=True)
    dst = os.path.join(trash_root, "%s_%d" % (tag, int(time.time() * 1000)))
    try:
        shutil.move(src_dir, dst)
    except OSError as e:
        print("    ⚠ 移入 .trash 失败（文件被占用？）%s：%s" % (src_dir, e))
        return None
    return dst


def db_has_project_rows(db_path, pid):
    """库里有 project_id=pid 的会话行吗（用来认「已迁走但目录还在」的残留）。"""
    if not os.path.exists(db_path):
        return False
    try:
        con = connect(db_path, readonly=True)
    except sqlite3.Error:
        return False
    try:
        for table, _idcol, _parents in SESSION_TABLES:
            if not has_table(con, table):
                continue
            n = con.execute("SELECT COUNT(*) FROM %s WHERE project_id=?" % table,
                            (pid,)).fetchone()[0]
            if n:
                return True
        return False
    finally:
        con.close()


def find_leftover_dirs(root):
    """找「已迁走但目录还在」的残留：pid>0、不在 projectlist、库里还有该 pid 的行。"""
    reg = connect(os.path.join(root, "registry.db"), readonly=True)
    registered = set()
    if has_table(reg, "projectlist"):
        registered = {r[0] for r in reg.execute("SELECT project_id FROM projectlist")}
    reg.close()
    found = []
    for ws in sorted(os.listdir(root)):
        ws_dir = os.path.join(root, ws)
        if not (ws.isdigit() and os.path.isdir(ws_dir)):
            continue
        for name in sorted(os.listdir(ws_dir)):
            if not (name.isdigit() and int(name) > 0):
                continue
            pid = int(name)
            if pid in registered:
                continue
            if db_has_project_rows(os.path.join(ws_dir, name, "project.db"), pid):
                found.append((ws, pid, os.path.join(ws_dir, name)))
    return found


def cleanup_leftovers(root, apply_changes, log):
    """把已迁走的残留目录移进 .trash。"""
    left = []
    for ws, pid, path in find_leftover_dirs(root):
        log("残留目录（已迁走）：%s" % path)
        if apply_changes:
            moved = move_to_trash(os.path.join(root, ".trash"), path,
                                  "leftover_pid%s_ws%s" % (pid, ws))
            if moved:
                log("    已移入 %s" % moved)
            else:
                left.append((ws, pid, path))
        else:
            left.append((ws, pid, path))
    return left


def migrate_workspace(root, ws_id, pid, src_dir, apply_changes, log):
    """迁移单个工作区里的单个 default 项目。"""
    src_db = os.path.join(src_dir, "project.db")
    dst_dir = os.path.join(root, str(ws_id), "0")
    dst_db = os.path.join(dst_dir, "project.db")
    if not os.path.exists(src_db):
        log("  源库不存在，跳过合并：%s" % src_db)
        return
    log("  合并 %s → %s" % (src_db, dst_db))
    if not apply_changes:
        log("    (干跑) 会话行将按 project_id=%d → 0 搬运" % pid)
        return
    how, stats = merge_project_db(src_db, dst_db, pid, 0, "未指定项目")
    log("    %s %s" % (how, stats))


def main():
    args = parse_args()
    root = os.path.abspath(args.root)
    reg_path = os.path.join(root, "registry.db")
    if not os.path.exists(reg_path):
        print("找不到 registry.db：%s" % reg_path)
        return 2
    log = print
    log("存储根：%s" % root)
    log("模式：%s" % ("真改(--apply)" if args.apply else "干跑(加 --apply 才真改)"))
    reg = connect(reg_path, readonly=not args.apply)
    defaults = find_default_projects(reg)
    trash = os.path.join(root, ".trash")
    for pid, ws, path, name in defaults:
        src_dir = os.path.join(root, str(ws), str(pid))
        log("default 项目：pid=%d ws=%d path=%s" % (pid, ws, path))
        migrate_workspace(root, ws, pid, src_dir, args.apply, log)
        if args.apply:
            reg.execute("DELETE FROM projectlist WHERE project_id=?", (pid,))
            reg.commit()
            log("    已删 registry.projectlist pid=%d" % pid)
            if os.path.isdir(src_dir):
                moved = move_to_trash(trash, src_dir, "pid%s_ws%s" % (pid, ws))
                if moved:
                    log("    项目源目录已移入 %s" % moved)
    if not defaults:
        log("没有待迁移的 default 项目（已迁完或从未生成）")
    reg.close()
    log("legacy inbox 迁移：%s" % migrate_legacy_inbox(root, args.apply, log))
    left = cleanup_leftovers(root, args.apply, log)
    log("残留目录：%d 个%s" % (len(left), "（未清掉，关掉占用进程后重跑本脚本）" if left else ""))
    return 0


def migrate_legacy_inbox(root, apply_changes, log):
    """旧布局的未指定项目库 <ws>/default/project.db ⇒ 并进 <ws>/0/project.db 后移入 .trash。"""
    touched = []
    if not os.path.isdir(root):
        return "no-root"
    for ws in sorted(os.listdir(root)):
        legacy_dir = os.path.join(root, ws, "default")
        legacy_db = os.path.join(legacy_dir, "project.db")
        if not (ws.isdigit() and os.path.exists(legacy_db)):
            continue
        dst_db = os.path.join(root, ws, "0", "project.db")
        log("legacy inbox：%s → %s" % (legacy_db, dst_db))
        if apply_changes:
            how, stats = merge_project_db(legacy_db, dst_db, 0, 0, "未指定项目")
            log("    %s %s" % (how, stats))
            moved = move_to_trash(os.path.join(root, ".trash"),
                                  legacy_dir, "legacy_inbox_ws%s" % ws)
            if moved:
                log("    旧 default 目录已移入 %s" % moved)
        touched.append(ws)
    return ("merged:" + ",".join(touched)) if touched else "none"


if __name__ == "__main__":
    sys.exit(main())
