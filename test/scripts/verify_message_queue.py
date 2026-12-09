#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""会话消息队列（project.db messagequeuelist）schema + 落库语义闸门。

覆盖三件事：
  1. 新库：messagequeuelist 建出（列名/顺序）+ 索引 + roundlist.insert_msg 到位；
  2. 老库迁移：prompt_ctx 真被删、insert_msg 补上、messagequeuelist 补建、老数据不丢；
  3. 队列语义：入队追加队尾（不插队）、按 sort 排序、标记位、改内容、单删/批删、会话与项目隔离。

DDL/补列/删列三张清单都从真源 src/storage/model/schema/project_schema.h 里抽，不抄第二份。
"""
import os
import re
import sqlite3
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SCHEMA_H = os.path.join(ROOT, "src", "storage", "model", "schema", "project_schema.h")

sys.stdout.reconfigure(errors="replace")

PASSED = 0
FAILED = 0


def check(name, cond, detail=""):
    global PASSED, FAILED
    if cond:
        PASSED += 1
        print("[PASS] %s" % name)
    else:
        FAILED += 1
        print("[FAIL] %s" % name)
        if detail:
            print("        %s" % detail)


def extract_ddl(text):
    m = re.search(r'kProjectDdl\s*=\s*R"SQL\((.*?)\)SQL"', text, re.S)
    return m.group(1) if m else ""


def extract_additions(text):
    block = re.search(r"kProjectColumnAdditions\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not block:
        return []
    out = []
    for line in block.group(1).splitlines():
        m = re.search(r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\}', line)
        if m:
            out.append((m.group(1), m.group(2), m.group(3)))
    return out


def extract_drops(text):
    block = re.search(r"kProjectColumnDrops\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not block:
        return []
    out = []
    for line in block.group(1).splitlines():
        m = re.search(r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\}', line)
        if m:
            out.append((m.group(1), m.group(2)))
    return out


def columns(conn, table):
    return [r[1] for r in conn.execute("PRAGMA table_info(%s)" % table).fetchall()]


def has_column(conn, table, col):
    return col in columns(conn, table)


def apply_schema(conn, ddl, additions, drops):
    """按 ensureProjectSchema 的顺序跑一遍：DDL → 补列 → 删列 → 索引。"""
    conn.executescript(ddl)
    for table, col, decl in additions:
        if not has_column(conn, table, col):
            conn.execute("ALTER TABLE %s ADD COLUMN %s %s" % (table, col, decl))
    for table, col in drops:
        if has_column(conn, table, col):
            try:
                conn.execute("ALTER TABLE %s DROP COLUMN %s" % (table, col))
            except sqlite3.OperationalError:
                pass  # 老 SQLite 不支持 DROP COLUMN ⇒ 跳过（不致命，同 C++ 侧口径）


def index_names(conn):
    return {r[0] for r in conn.execute(
        "SELECT name FROM sqlite_master WHERE type='index'").fetchall()}


OLD_ROUNDLIST = """
CREATE TABLE roundlist (
  round_id           INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id   INTEGER NOT NULL,
  conv_id       INTEGER NOT NULL,
  subid        INTEGER NOT NULL DEFAULT 0,
  msg_id    INTEGER NOT NULL DEFAULT 0,
  round_no     INTEGER NOT NULL DEFAULT 0,
  model_id     TEXT    NOT NULL DEFAULT '',
  systemmsg    TEXT    NOT NULL DEFAULT '',
  usermsg      TEXT    NOT NULL DEFAULT '',
  think        TEXT    NOT NULL DEFAULT '',
  content      TEXT    NOT NULL DEFAULT '',
  toolcalls    TEXT    NOT NULL DEFAULT '',
  section      TEXT    NOT NULL DEFAULT '',
  usage        TEXT    NOT NULL DEFAULT '',
  createtime   INTEGER NOT NULL,
  lastupdate   INTEGER NOT NULL,
  usage_tokens INTEGER NOT NULL DEFAULT 0,
  performtk    REAL    NOT NULL DEFAULT 0,
  prompt_ctx   TEXT    NOT NULL DEFAULT ''
);
INSERT INTO roundlist(project_id, conv_id, usermsg, createtime, lastupdate)
VALUES(7, 3, '老库的一轮', 111, 222);
"""


def enqueue(conn, pid, conv, mid, msgtype, message, msgflag=0):
    cur = conn.execute(
        "SELECT COALESCE(MAX(sort),0)+1 FROM messagequeuelist WHERE project_id=? AND conv_id=?",
        (pid, conv))
    sort = cur.fetchone()[0]
    conn.execute(
        "INSERT INTO messagequeuelist(project_id, conv_id, mid, msgtype, msgflag, message,"
        " createts, lastupdate, sort) VALUES(?,?,?,?,?,?,?,?,?)",
        (pid, conv, mid, msgtype, msgflag, message, 1000, 1000, sort))
    return conn.execute("SELECT last_insert_rowid()").fetchone()[0]


def main():
    if not os.path.exists(SCHEMA_H):
        print("[FAIL] schema 真源不存在: %s" % SCHEMA_H)
        return 1
    with open(SCHEMA_H, "r", encoding="utf-8") as f:
        text = f.read()
    ddl = extract_ddl(text)
    additions = extract_additions(text)
    drops = extract_drops(text)
    check("schema 真源抽出 DDL", bool(ddl), "kProjectDdl 没抽到")
    check("schema 真源抽出补列清单", len(additions) > 0)
    check("schema 真源抽出删列清单", ("roundlist", "prompt_ctx") in drops, str(drops))
    check("删列清单含 roundlist.prompt_ctx", ("roundlist", "prompt_ctx") in drops)

    tmpdir = tempfile.mkdtemp(prefix="verify_queue_", dir=os.path.join(HERE, "..", "tmp")
                              if os.path.isdir(os.path.join(HERE, "..", "tmp")) else None)

    # ---- 1. 新库 ----
    db1 = os.path.join(tmpdir, "new.db")
    conn = sqlite3.connect(db1)
    apply_schema(conn, ddl, additions, drops)
    cols = columns(conn, "messagequeuelist")
    expect = ["id", "project_id", "convId", "mid", "msgtype", "msgflag",
              "message", "createts", "lastupdate", "sort"]
    check("新库建出 messagequeuelist", len(cols) == len(expect), str(cols))
    check("messagequeuelist 列名与顺序", cols == expect, "actual=%s expect=%s" % (cols, expect))
    check("队列索引建出 idx_msgqueue_conv", "idx_msgqueue_conv" in index_names(conn))
    check("新库 roundlist 有 insert_msg", has_column(conn, "roundlist", "insert_msg"))
    check("新库 roundlist 无 prompt_ctx", not has_column(conn, "roundlist", "prompt_ctx"))
    conn.close()

    # ---- 2. 老库迁移 ----
    db2 = os.path.join(tmpdir, "old.db")
    conn = sqlite3.connect(db2)
    conn.executescript(OLD_ROUNDLIST)
    conn.commit()
    apply_schema(conn, ddl, additions, drops)
    check("老库 prompt_ctx 真被删", not has_column(conn, "roundlist", "prompt_ctx"))
    check("老库补上 insert_msg", has_column(conn, "roundlist", "insert_msg"))
    check("老库补建 messagequeuelist", len(columns(conn, "messagequeuelist")) == len(expect))
    rows = conn.execute("SELECT usermsg, createtime FROM roundlist").fetchall()
    check("老库数据没丢", len(rows) == 1 and rows[0][0] == "老库的一轮", str(rows))
    conn.close()

    # ---- 3. 队列语义 ----
    db3 = os.path.join(tmpdir, "sem.db")
    conn = sqlite3.connect(db3)
    apply_schema(conn, ddl, additions, drops)
    a = enqueue(conn, 1, 10, 100, 1, "第一条")
    b = enqueue(conn, 1, 10, 101, 1, "第二条")
    c = enqueue(conn, 1, 10, 102, 1, "第三条")
    rows = conn.execute(
        "SELECT msgqueue_id, message, sort, mid FROM messagequeuelist"
        " WHERE project_id=1 AND conv_id=10 ORDER BY sort ASC, msgqueue_id ASC").fetchall()
    check("入队顺序=入队先后（不插队）",
          [r[1] for r in rows] == ["第一条", "第二条", "第三条"], str(rows))
    check("sort 逐项递增", [r[2] for r in rows] == [1, 2, 3], str(rows))
    check("mid 随行落库", [r[3] for r in rows] == [100, 101, 102], str(rows))
    check("行 id 自增", [r[0] for r in rows] == [a, b, c], str(rows))

    conn.execute("UPDATE messagequeuelist SET message=?, lastupdate=? WHERE msgqueue_id=?",
                 ("改过的第一条", 2000, a))
    got = conn.execute("SELECT message FROM messagequeuelist WHERE msgqueue_id=?", (a,)).fetchone()[0]
    check("改内容生效", got == "改过的第一条", got)

    conn.execute("UPDATE messagequeuelist SET msgflag=1 WHERE msgqueue_id=?", (b,))
    got = conn.execute("SELECT msgflag FROM messagequeuelist WHERE msgqueue_id=?", (b,)).fetchone()[0]
    check("标记位置 1（插入模式）", got == 1, str(got))

    other = enqueue(conn, 1, 11, 200, 1, "别的会话")
    enqueue(conn, 2, 10, 300, 1, "别的项目")
    rows = conn.execute(
        "SELECT msgqueue_id FROM messagequeuelist WHERE project_id=1 AND conv_id=10"
        " ORDER BY sort ASC, msgqueue_id ASC").fetchall()
    check("会话隔离（别的会话不进本会话列表）", len(rows) == 3, str(rows))
    hit = conn.execute(
        "SELECT COUNT(*) FROM messagequeuelist WHERE project_id=1 AND conv_id=10 AND msgqueue_id=?",
        (other,)).fetchone()[0]
    check("别的会话的行不被本会话看见", hit == 0, str(hit))

    conn.execute("DELETE FROM messagequeuelist WHERE project_id=1 AND conv_id=10 AND msgqueue_id=?", (a,))
    left = conn.execute(
        "SELECT COUNT(*) FROM messagequeuelist WHERE project_id=1 AND conv_id=10 AND msgqueue_id=?",
        (a,)).fetchone()[0]
    check("删单行生效", left == 0, str(left))

    conn.execute("DELETE FROM messagequeuelist WHERE project_id=1 AND conv_id=10 AND msgqueue_id IN (?,?)",
                 (b, c))
    left = conn.execute(
        "SELECT COUNT(*) FROM messagequeuelist WHERE project_id=1 AND conv_id=10").fetchone()[0]
    check("批量删（消费后清理已发项）生效", left == 0, str(left))
    surv = conn.execute(
        "SELECT COUNT(*) FROM messagequeuelist WHERE msgqueue_id=?", (other,)).fetchone()[0]
    check("批量删不跨会话", surv == 1, str(surv))
    conn.close()

    try:
        for f in os.listdir(tmpdir):
            os.remove(os.path.join(tmpdir, f))
        os.rmdir(tmpdir)
    except OSError:
        pass

    print("===========")
    print("Total: %d/%d" % (PASSED, PASSED + FAILED))
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
