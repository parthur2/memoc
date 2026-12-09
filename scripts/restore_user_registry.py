#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""一次性数据恢复脚本（事故善后，非产品代码）。

背景：p1_build.py --deploy 曾用「构建目录那份空 registry.db」覆盖用户真库，
      导致 providers / models / base_config / agent_config / workspaces / projectlist 丢失。
      崩溃根因（同线程二次 lock）已另行修复。

真源库（被覆盖前的用户库）：build/release/workspace/registry.db   —— schema 4
在用库（现在被代码读写的）：  build/release/.memoc/workspace/registry.db —— schema 6

恢复原则：
  ① 只做**可确定映射**的搬运；表结构差异只允许已知的一处（models.id -> models.mid）。
  ② 键冲突一律**新库优先**（新库是当前版本代码写出来的，不能被旧数据覆盖）。
  ③ 幂等：重复执行不会产生重复行。
  ④ 全程事务；任一步失败即整体回滚。

用法：python tmp/restore_user_registry.py [--dry-run]
"""
import os
import shutil
import sqlite3
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OLD_DB = os.path.join(ROOT, "build", "release", "workspace", "registry.db")
NEW_DB = os.path.join(ROOT, "build", "release", ".memoc", "workspace", "registry.db")
BACKUP_DIR = os.path.join(ROOT, "build", "release", "_backup_registry")

DRY = "--dry-run" in sys.argv

# 🔴 **不照搬的老键**（值是"老版本的默认值"，但当前代码的默认值已经变了）。
#    照搬 = 把新版**有意改过**的行为改回去 ⇒ 功能退化。
#    判据：该键直接决定「子 Agent 调度是否工作」，且新代码默认值 ≠ 老库值。
SKIP_KEYS = {
    # 主角色 Agent 名。老库 'default' 是**老版本的角色名**；当前版本引入了
    # scheduler（调度者，会派 worker 子 Agent），代码默认值 = 'scheduler'。
    # 恢复成 'default' ⇒ 主角色不再是调度者 ⇒ 桌面端一个子 Agent 都派不出去
    # （2026-10-28 实测：人话闸门第 1 轮 600s 超时，子 Agent 计数 0/0/0）。
    ("agent.agent", "default_main_agent"),
    # 主会话最大轮数。代码默认值 = 20（settings.h 注释「最大轮数（防失控）」）；
    # 老库 = 999，是老版本刻意放宽的值。恢复 999 = 抵消新版的防失控收紧
    # ⇒ 模型原地振荡时不会在 20 轮停下，只会一路撞 10 分钟单轮上限。
    ("agent.round", "max_rounds"),
    # guard 循环检测的「参与判段的最小字符数」。代码默认值 = 30
    # （settings.h:86「循环段最小字符数」）；老库 = 80。
    # 该值越大 ⇒ 只有越长的段才参与判定 ⇒ 循环检测**更松** ⇒ 短循环漏检
    # ⇒ 恢复 80 = 削弱新版收紧（与上面 max_rounds 同向）。
    ("agent.guard", "min_section_chars"),
}


def log(msg):
    print(msg, flush=True)


def backup_db(src_path, tag):
    """用 SQLite backup API 做一致快照（WAL 场景下只拷主文件会丢数据）。"""
    os.makedirs(BACKUP_DIR, exist_ok=True)
    dst = os.path.join(BACKUP_DIR, "%s.%s" % (tag, time.strftime("%Y%m%d_%H%M%S")))
    src = sqlite3.connect("file:%s?mode=ro" % src_path.replace("\\", "/"), uri=True)
    out = sqlite3.connect(dst)
    src.backup(out)
    out.close()
    src.close()
    log("  备份 -> %s (%d bytes)" % (os.path.relpath(dst, ROOT), os.path.getsize(dst)))
    return dst


def rows(conn, table, order=""):
    sql = "SELECT * FROM %s%s" % (table, (" ORDER BY " + order) if order else "")
    cur = conn.execute(sql)
    cols = [d[0] for d in cur.description]
    return cols, [dict(zip(cols, r)) for r in cur.fetchall()]


def insert_dict(conn, table, data):
    cols = list(data.keys())
    sql = "INSERT INTO %s (%s) VALUES (%s)" % (
        table, ",".join(cols), ",".join(["?"] * len(cols)))
    conn.execute(sql, [data[c] for c in cols])


def main():
    if not os.path.exists(OLD_DB):
        log("找不到真源库：%s" % OLD_DB)
        return 2
    if not os.path.exists(NEW_DB):
        log("找不到在用库：%s" % NEW_DB)
        return 2

    log("=== 恢复前 ===")
    old = sqlite3.connect("file:%s?mode=ro" % OLD_DB.replace("\\", "/"), uri=True)
    new = sqlite3.connect(NEW_DB)
    for t in ("providers", "models", "base_config", "agent_config", "workspaces", "projectlist"):
        log("  %-14s old=%-4d new=%d" % (
            t, old.execute("SELECT COUNT(*) FROM " + t).fetchone()[0],
            new.execute("SELECT COUNT(*) FROM " + t).fetchone()[0]))

    if DRY:
        log("\n[dry-run] 不做任何写入。")
        old.close()
        new.close()
        return 0

    log("\n=== 备份 ===")
    backup_db(NEW_DB, "registry.db")

    new.execute("PRAGMA foreign_keys=ON")
    try:
        # ---------- 1. providers（列名完全一致，原样搬） ----------
        cols, ps = rows(old, "providers", "id")
        added = 0
        for p in ps:
            cur = new.execute("SELECT 1 FROM providers WHERE id=?", (p["id"],)).fetchone()
            if cur:
                continue
            insert_dict(new, "providers", p)
            added += 1
        log("\n[1] providers：搬入 %d 行（共 %d）" % (added, len(ps)))

        # ---------- 2. models（唯一结构差异：id -> mid） ----------
        # 🔴 新库多了一个部分唯一索引 ux_models_default（is_default=1 全局唯一），
        #    而老库（schema 4）有两个 is_default=1（provider 1 的 MiniMax-M3、provider 2 的 qwen27B）。
        #    收敛口径**沿用 schema v5->v6 迁移的既定规则**（registry_schema.h:84-86）：
        #      UPDATE models SET is_default=0 WHERE is_default=1 AND mid NOT IN
        #        (SELECT mid FROM models WHERE is_default=1 ORDER BY sort_order, mid LIMIT 1);
        #    即**全局只留 1 个默认**（sort_order 最小、其次 mid 最小），其余置 0。
        cols, ms = rows(old, "models", "id")
        keep_default = None
        for m in sorted(ms, key=lambda r: (r["sort_order"], r["id"])):
            if m["is_default"] == 1:
                keep_default = m["id"]
                break
        added = 0
        demoted = 0
        for m in ms:
            m2 = dict(m)
            mid = m2.pop("id")                # 主键列改名
            m2["mid"] = mid
            if m2["is_default"] == 1 and mid != keep_default:
                m2["is_default"] = 0
                demoted += 1
            cur = new.execute("SELECT 1 FROM models WHERE mid=?", (m2["mid"],)).fetchone()
            if cur:
                continue
            insert_dict(new, "models", m2)
            added += 1
        log("[2] models：搬入 %d 行（共 %d，id -> mid；默认模型保留 mid=%s，"
            "降级 %d 个以满足 ux_models_default）" % (added, len(ms), keep_default, demoted))

        # ---------- 3/4. base_config & agent_config（按 (keypath,keyname) 去重，新库优先） ----------
        #   id 是纯自增主键、无外部引用 ⇒ **不搬 id**，让 SQLite 自行分配（否则与新库已占用的 id 撞）。
        for t in ("base_config", "agent_config"):
            _, rs = rows(old, t, "id")
            added = 0
            skipped = 0
            deleted = 0
            for r in rs:
                key = (r["keypath"], r["keyname"])
                cur = new.execute(
                    "SELECT id FROM %s WHERE keypath=? AND keyname=?" % t,
                    (r["keypath"], r["keyname"])).fetchone()
                if key in SKIP_KEYS:
                    skipped += 1
                    # 🔴 自愈：若之前已经把这一行错误地恢复进来了 ⇒ **删掉它**，
                    #    让代码默认值生效（脚本要能修自己造出来的问题）。
                    if cur:
                        new.execute("DELETE FROM %s WHERE keypath=? AND keyname=?" % t,
                                    (r["keypath"], r["keyname"]))
                        deleted += 1
                    continue
                if cur:
                    continue
                r2 = dict(r)
                r2.pop("id", None)
                insert_dict(new, t, r2)
                added += 1
            log("[%s] %s：补入 %d 行（共 %d，id 由新库自增；跳过 %d 个「当前默认值已变」的键，"
                "其中 %d 行是之前误恢复的、已删除以恢复代码默认值）" % (
                    "3" if t == "base_config" else "4", t, added, len(rs), skipped, deleted))

        # ---------- 5. workspaces（补老库独有的工作区） ----------
        _, ws = rows(old, "workspaces", "workspace_id")
        added = 0
        for w in ws:
            cur = new.execute("SELECT 1 FROM workspaces WHERE workspace_id=?",
                              (w["workspace_id"],)).fetchone()
            if cur:
                continue
            insert_dict(new, "workspaces", w)
            added += 1
        log("[5] workspaces：补入 %d 行（共 %d）" % (added, len(ws)))

        # ---------- 6. projectlist ----------
        #   老库 2 条的 path/display_name 是**仅存的项目路径元数据**（新路径下的
        #   project.db 里 path 已被清空）。搬进来；path_key 必须与 path 一致 ——
        #   判重是 `path_key == abs_path` 精确匹配（见 project_model.cpp ensure/findByPath）。
        #   root_dir 统一写 to_string(project_id)（与 registry_store.h 的口径一致；
        #   路由真正用的是 project_id，root_dir 只用于回显）。
        _, pjs = rows(old, "projectlist", "project_id")
        added = 0
        for p in pjs:
            cur = new.execute("SELECT 1 FROM projectlist WHERE project_id=?",
                              (p["project_id"],)).fetchone()
            if cur:
                continue
            p2 = dict(p)
            p2["path_key"] = p2["path"]
            p2["root_dir"] = str(p2["project_id"])
            insert_dict(new, "projectlist", p2)
            added += 1
        log("[6] projectlist：搬入 %d 行（共 %d）" % (added, len(pjs)))

        new.commit()
        log("\n=== 提交完成 ===")
    except Exception as e:
        new.rollback()
        log("\n!!! 失败已回滚：%r" % (e,))
        old.close()
        new.close()
        return 1

    log("\n=== 恢复后 ===")
    for t in ("providers", "models", "base_config", "agent_config", "workspaces", "projectlist"):
        log("  %-14s %d" % (t, new.execute("SELECT COUNT(*) FROM " + t).fetchone()[0]))
    log("\nproviders / models 抽样：")
    for r in new.execute("SELECT id,name,base_url FROM providers ORDER BY id"):
        log("  provider %s" % (r,))
    for r in new.execute("SELECT mid,provider_id,model_id,is_default FROM models ORDER BY mid"):
        log("  model %s" % (r,))
    log("workspaces：")
    for r in new.execute("SELECT workspace_id,name FROM workspaces ORDER BY workspace_id"):
        log("  %s" % (r,))
    log("projectlist：")
    for r in new.execute("SELECT project_id,workspace_id,path,display_name,session_count "
                         "FROM projectlist ORDER BY project_id"):
        log("  %s" % (r,))

    old.close()
    new.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
