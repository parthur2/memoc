#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""模型标识统一为 models.mid 的 schema + 老库迁移闸门。

覆盖三件事：
  1. 新库：models 表主键列叫 **mid**（不是 id），UNIQUE(provider_id, model_id) 仍在
     （模型名可跨供应商重名 ⇒ 名字不是标识，必须靠 mid 唯一）；
  2. 老库迁移：有 id 没有 mid 时 `ALTER TABLE models RENAME COLUMN id TO mid` 成功，
     **数据一行不丢**、自增序列继续（新建的行 id 接着老号走，不与老行撞号）；
  3. 迁移幂等：已是 mid 的库再跑一次不动手（有 mid 就不再改名）。

DDL 从真源 src/storage/model/schema/registry_schema.h 抽，不抄第二份。
"""
import os
import re
import sqlite3
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SCHEMA_H = os.path.join(ROOT, "src", "storage", "model", "schema", "registry_schema.h")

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
    m = re.search(r'kRegistryDdl\s*=\s*R"SQL\((.*?)\)SQL"', text, re.S)
    return m.group(1) if m else ""


def columns(conn, table):
    return [r[1] for r in conn.execute("PRAGMA table_info(%s)" % table).fetchall()]


OLD_MODELS = """
CREATE TABLE providers (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  name         TEXT    NOT NULL UNIQUE,
  display_name TEXT,
  api_type     TEXT    NOT NULL DEFAULT 'openai',
  base_url     TEXT    NOT NULL DEFAULT '',
  api_key      TEXT    NOT NULL DEFAULT '',
  api_format   TEXT    NOT NULL DEFAULT 'chat_completions',
  status       INTEGER NOT NULL DEFAULT 1,
  sort_order   INTEGER NOT NULL DEFAULT 0,
  extra        TEXT    NOT NULL DEFAULT '{}',
  created_at   INTEGER NOT NULL,
  updated_at   INTEGER NOT NULL
);
CREATE TABLE models (
  id             INTEGER PRIMARY KEY AUTOINCREMENT,
  provider_id    INTEGER NOT NULL REFERENCES providers(id) ON DELETE CASCADE,
  model_id       TEXT    NOT NULL,
  display_name   TEXT,
  model_type     TEXT    NOT NULL DEFAULT 'text',
  is_default     INTEGER NOT NULL DEFAULT 0,
  status         INTEGER NOT NULL DEFAULT 1,
  context_window INTEGER,
  max_output     INTEGER,
  pricing        TEXT    NOT NULL DEFAULT '{}',
  extra          TEXT    NOT NULL DEFAULT '{}',
  sort_order     INTEGER NOT NULL DEFAULT 0,
  created_at     INTEGER NOT NULL,
  updated_at     INTEGER NOT NULL,
  UNIQUE(provider_id, model_id)
);
INSERT INTO providers(id, name, display_name, base_url, api_key, created_at, updated_at)
VALUES(1, 'p1', '供应商一', 'http://127.0.0.1:1', 'k1', 1, 1);
INSERT INTO models(id, provider_id, model_id, display_name, is_default, created_at, updated_at)
VALUES(7, 1, 'gpt-x', '别名X', 1, 1, 1);
INSERT INTO models(id, provider_id, model_id, display_name, is_default, created_at, updated_at)
VALUES(9, 1, 'gpt-y', '别名Y', 0, 1, 1);
"""


def migrate(conn):
    """按 C++ 侧 migrateModelsMid 的口径：有 id 且没有 mid 才改名。"""
    cols = columns(conn, "models")
    if "mid" in cols or "id" not in cols:
        return False
    conn.execute("ALTER TABLE models RENAME COLUMN id TO mid;")
    conn.commit()
    return True


def main():
    if not os.path.exists(SCHEMA_H):
        print("[FAIL] schema 真源不存在: %s" % SCHEMA_H)
        return 1
    with open(SCHEMA_H, "r", encoding="utf-8") as f:
        text = f.read()
    ddl = extract_ddl(text)
    check("schema 真源抽出 registry DDL", bool(ddl))
    check("DDL 里 models 主键列叫 mid", "mid             INTEGER PRIMARY KEY AUTOINCREMENT" in ddl)
    check("DDL 里 models 仍有 model_id 字符串列",
          re.search(r"model_id\s+TEXT\s+NOT NULL", ddl) is not None)
    check("DDL 里 UNIQUE(provider_id, model_id) 仍在",
          "UNIQUE(provider_id, model_id)" in ddl)
    check("DDL 里「只留一个 is_default」按 mid 写",
          "is_default=0 WHERE is_default=1 AND mid NOT IN" in ddl)

    tmpdir = tempfile.mkdtemp(prefix="verify_mid_")

    # ---- 1. 新库：DDL 直接建出 mid ----
    db = os.path.join(tmpdir, "new.db")
    conn = sqlite3.connect(db)
    conn.executescript(ddl)
    cols = columns(conn, "models")
    check("新库 models 主键列 = mid", "mid" in cols and "id" not in cols, str(cols))
    conn.execute(
        "INSERT INTO providers(id, name, display_name, base_url, api_key, created_at, updated_at)"
        " VALUES(1,'p1','P1','http://x','k',1,1)")
    conn.execute(
        "INSERT INTO models(provider_id, model_id, display_name, is_default, created_at, updated_at)"
        " VALUES(1,'gpt-x','别名X',1,1,1)")
    mid = conn.execute("SELECT mid FROM models").fetchone()[0]
    check("新库写入后 mid 是自增整数", isinstance(mid, int) and mid > 0, str(mid))
    conn.close()

    # ---- 2. 老库迁移 ----
    db = os.path.join(tmpdir, "old.db")
    conn = sqlite3.connect(db)
    conn.executescript(OLD_MODELS)
    conn.commit()
    moved = migrate(conn)
    cols = columns(conn, "models")
    check("老库迁移执行了改名", moved)
    check("老库改完后主键列 = mid", "mid" in cols and "id" not in cols, str(cols))
    rows = conn.execute("SELECT mid, model_id, display_name FROM models ORDER BY mid").fetchall()
    check("老库模型数据一行不丢", len(rows) == 2, str(rows))
    check("老库 mid 沿用原 id 值（7 / 9）",
          [r[0] for r in rows] == [7, 9], str(rows))
    check("老库 model_id 仍是字符串", rows and isinstance(rows[0][1], str), str(rows))
    # 自增序列继续（不能与老行撞号）
    conn.execute(
        "INSERT INTO models(provider_id, model_id, display_name, is_default, created_at, updated_at)"
        " VALUES(1,'gpt-z','别名Z',0,1,1)")
    new_mid = conn.execute("SELECT MAX(mid) FROM models").fetchone()[0]
    check("迁移后新增行 mid 不与老行撞号", new_mid not in (7, 9), str(new_mid))
    conn.close()

    # ---- 3. 迁移幂等 ----
    db = os.path.join(tmpdir, "again.db")
    conn = sqlite3.connect(db)
    conn.executescript(OLD_MODELS)
    conn.commit()
    migrate(conn)
    moved2 = migrate(conn)
    cols2 = columns(conn, "models")
    check("已是 mid 的库再迁移 = 不动手", moved2 is False)
    check("幂等迁移后列名不变", "mid" in cols2 and "id" not in cols2, str(cols2))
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
