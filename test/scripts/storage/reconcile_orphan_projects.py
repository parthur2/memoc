#!/usr/bin/env python3
"""reconcile_orphan_projects.py —— 孤儿 project.db 处置（注册回 registry + 同 path 归并）。

为什么需要它：项目库落在 <root>/<wsId>/<pid>/project.db，但「这个库属于哪个项目」
只登记在 registry.db 的 projectlist 里。早期版本把会话写进库时没同步写注册行
（或注册行写的是另一种斜杠形式、ensure 精确匹配命中不了）⇒ 库还在、会话数据还在，
可 UI 里没有这个项目 ⇒ 数据「看不见」。

处置口径（用户 2026-10-28 确认）：
  ① 先整包备份到 <root>/.trash/reconcile_<ts>/（含 registry.db）—— 可回滚。
  ② **同一路径的重复库**（同一个项目被开了两个库）⇒ 把会话数据搬进目标库。
  ③ 其余孤儿库 ⇒ **补回 projectlist 注册行**，让它们重新可见（不搬数据）。
  ④ 旧 schema 的库（列名还是 id/convId）⇒ 先做与 C++ kProjectColumnRenames 一致的
     列改名，剩下的补列/索引/config 迁移交给程序首次打开该库时自动完成（幂等）。

路径口径（关键）：程序侧 midware/config/agent_config_support.cpp::normalizePath
把路径统一成**正斜杠**（反斜杠 → 正斜杠）⇒ 注册行的 path/path_key 必须也是正斜杠形式，
否则程序下次 ensure 时精确匹配不上 ⇒ 又会新建一个库 ⇒ 又变孤儿。
所以本脚本：分组键 = 规范 path（正斜杠 + 小写），且会把组内会话的 config.cwd
统一改写成规范 path。

跑法：
    python test/scripts/storage/reconcile_orphan_projects.py                # dry-run，只出计划
    python test/scripts/storage/reconcile_orphan_projects.py --apply        # 真执行
"""
import argparse
import json
import os
import re
import shutil
import sqlite3
import sys
import time

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

# 老库改列名：与 src/storage/model/schema/project_schema.h::kProjectColumnRenames 逐条一致。
# 🔴 必须与 C++ 同口径：改一半会让库处于「一半新一半旧」的中间态 ⇒ 程序打开时补列补不对。
COLUMN_RENAMES = [
    ("conversationlist", "id", "conv_id"),
    ("messagelist", "id", "msg_id"),
    ("messagelist", "convId", "conv_id"),
    ("messagequeuelist", "id", "msgqueue_id"),
    ("messagequeuelist", "convId", "conv_id"),
    ("oplogs", "id", "oplog_id"),
    ("oplogs", "convId", "conv_id"),
    ("oplogs", "messageId", "msg_id"),
    ("roundlist", "id", "round_id"),
    ("roundlist", "convId", "conv_id"),
    ("roundlist", "messageId", "msg_id"),
    ("toolcalls", "id", "toolcall_id"),
    ("toolcalls", "convId", "conv_id"),
    ("toolcalls", "messageId", "msg_id"),
    ("subagentlist", "convId", "conv_id"),
]

# 表 → 主键列；其余列按「同名即引用」规则重映射。
TABLES = ["conversationlist", "messagelist", "roundlist", "toolcalls",
          "oplogs", "subagentlist", "messagequeuelist"]
PK_OF = {"conversationlist": "conv_id", "messagelist": "msg_id", "roundlist": "round_id",
         "toolcalls": "toolcall_id", "oplogs": "oplog_id", "subagentlist": "subid",
         "messagequeuelist": "msgqueue_id"}
# 引用列 → 指向的表（重映射时查对应表的主键映射）
REF_OF = {"conv_id": "conversationlist", "msg_id": "messagelist", "roundid": "roundlist",
          "mid": "messagelist", "subid": "subagentlist"}


def cols_of(con, table):
    return [r[1] for r in con.execute("pragma table_info(%s)" % table)]


def has_table(con, table):
    r = con.execute("select name from sqlite_master where type='table' and name=?", (table,)).fetchone()
    return r is not None


def normalize_path(p):
    """规范路径 = 正斜杠 + 去尾斜杠（对齐 midware 的 normalizePath）。"""
    return (p or "").replace("\\", "/").rstrip("/")


def repair_json(s):
    """修复老版本手工拼 JSON 留下的**非法转义**（`\\a` 这类未转义反斜杠）。

    逐字符扫描：合法 JSON 转义原样保留，非法转义（`\\` 后跟非转义字符）的反斜杠加倍。
    """
    valid = '"\\/bfnrtu'
    out = []
    i = 0
    n = len(s)
    while i < n:
        ch = s[i]
        if ch == "\\" and i + 1 < n:
            nxt = s[i + 1]
            if nxt in valid:
                out.append(ch)
                out.append(nxt)
                i += 2
                continue
            out.append("\\\\")
            i += 1
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def raw_path_to_path(raw):
    """把 JSON 字符串**原始片段**还原成路径真值（不做 json.loads）。

    🔴 为什么不能直接 json.loads：老版本把 Windows 路径塞进 JSON 时，反斜杠被当成了
    JSON 转义前缀 ⇒ `\\build` 里的 `\\b` 被解码成 backspace（字母 b 被吃掉）、
    `\\release` 里的 `\\r` 被解码成 carriage return（字母 r 被吃掉）⇒
    **解码后信息已丢失，无法还原**。必须回到原始文本，按「路径分隔符」语义还原：
      `\\` → 反斜杠；`\\b` / `\\f` / `\\n` / `\\r` / `\\t` → 反斜杠 + 该字母；
      `\\u0008` → 反斜杠 + b（其余控制字符同理）。
    """
    out = []
    i = 0
    n = len(raw)
    ctrl = {8: "b", 9: "t", 10: "n", 12: "f", 13: "r"}
    while i < n:
        ch = raw[i]
        if ch != "\\" or i + 1 >= n:
            out.append(ch)
            i += 1
            continue
        nxt = raw[i + 1]
        if nxt == "\\":
            out.append("\\")
            i += 2
            continue
        if nxt == '"':
            out.append('"')
            i += 2
            continue
        if nxt == "/":
            out.append("/")
            i += 2
            continue
        if nxt == "u" and i + 5 < n:
            try:
                code = int(raw[i + 2:i + 6], 16)
            except ValueError:
                code = -1
            if code in ctrl:
                out.append("\\" + ctrl[code])
            elif code >= 0:
                out.append(chr(code))
            i += 6
            continue
        if nxt in "bfnrt":
            out.append("\\" + nxt)
            i += 2
            continue
        out.append("\\" + nxt)
        i += 2
    return "".join(out)


def extract_cwd_raw(cfg):
    """从（可能是坏 JSON 的）config 文本里取出 cwd 的**路径真值**。"""
    if not cfg:
        return ""
    m = re.search(r'"cwd"\s*:\s*"((?:[^"\\]|\\.)*)"', cfg)
    if m:
        return raw_path_to_path(m.group(1))
    try:
        val = json.loads(repair_json(cfg)).get("cwd", "")
    except Exception:
        return ""
    return raw_path_to_path(val.replace("\\", "\\\\")) if val else ""


def read_project_meta(db_path):
    """读项目库的项目元信息（path / display_name / schema_version）。"""
    out = {"path": "", "display_name": "", "schema_version": 0}
    if not os.path.exists(db_path):
        return out
    try:
        con = sqlite3.connect(db_path)
        if has_table(con, "project"):
            row = con.execute("select path, display_name, schema_version from project limit 1").fetchone()
            if row:
                out["path"] = row[0] or ""
                out["display_name"] = row[1] or ""
                out["schema_version"] = row[2] if row[2] is not None else 0
        con.close()
    except Exception:
        pass
    return out


def read_cwds(db_path):
    """读库内所有会话的 config.cwd（去重、非空、保序）。"""
    out = []
    if not os.path.exists(db_path):
        return out
    try:
        con = sqlite3.connect(db_path)
        if not has_table(con, "conversationlist"):
            con.close()
            return out
        for (cfg,) in con.execute("select config from conversationlist"):
            cwd = extract_cwd_raw(cfg)
            if cwd and cwd not in out:
                out.append(cwd)
        con.close()
    except Exception:
        pass
    return out


def scan(root):
    """扫描根目录下的所有项目库。返回 [{ws, pid, dir, db, meta, cwds}]。"""
    libs = []
    for ws in sorted(os.listdir(root)):
        if ws.startswith("."):
            continue
        wsdir = os.path.join(root, ws)
        if not os.path.isdir(wsdir):
            continue
        for pid in sorted(os.listdir(wsdir)):
            pdir = os.path.join(wsdir, pid)
            db = os.path.join(pdir, "project.db")
            if not os.path.isfile(db):
                continue
            libs.append({
                "ws": ws, "pid": pid, "dir": pdir, "db": db,
                "meta": read_project_meta(db),
                "cwds": read_cwds(db),
            })
    return libs


def registered_map(reg_path):
    """读 registry.db 的 projectlist ⇒ {规范 path: row}（按规范 path 匹配，与程序口径一致）。"""
    out = {}
    con = sqlite3.connect(reg_path)
    con.row_factory = sqlite3.Row
    for r in con.execute("select * from projectlist"):
        out[normalize_path(r["path"]).lower()] = dict(r)
    con.close()
    return out


def backup(root, stamp):
    """整包备份 registry.db + 所有项目库目录 ⇒ <root>/.trash/reconcile_<ts>/。"""
    dst = os.path.join(root, ".trash", "reconcile_" + stamp)
    os.makedirs(dst, exist_ok=True)
    reg = os.path.join(root, "registry.db")
    if os.path.exists(reg):
        shutil.copy2(reg, os.path.join(dst, "registry.db"))
    for ws in sorted(os.listdir(root)):
        if ws.startswith("."):
            continue
        wsdir = os.path.join(root, ws)
        if not os.path.isdir(wsdir):
            continue
        for pid in sorted(os.listdir(wsdir)):
            pdir = os.path.join(wsdir, pid)
            if os.path.isfile(os.path.join(pdir, "project.db")):
                shutil.copytree(pdir, os.path.join(dst, ws + "_" + pid))
    return dst


def next_pk(con, table, pk):
    row = con.execute("select coalesce(max(%s),0) from %s" % (pk, table)).fetchone()
    return int(row[0] or 0)


def default_for(info):
    """目标表里源表没有的列 ⇒ 按目标列口径补默认值（NOT NULL 必填，否则插不进去）。"""
    if not info:
        return None
    ctype = info[2] or ""
    notnull = info[3]
    dflt = info[4]
    if dflt is not None:
        return dflt
    if not notnull:
        return None
    t = ctype.upper()
    if "INT" in t or "REAL" in t or "NUM" in t or t == "":
        return 0
    return ""


def merge_library(src_db, dst_db, dst_pid, seen_conv_ids):
    """把源库的会话数据搬进目标库（主键重映射 + 引用列重映射 + project_id 改写）。

    🔴 conversationId 是**全局唯一**的会话标识 ⇒ 目标库已有同名（或本次已搬过）时
       该会话**跳过不搬**（并报告）—— 否则唯一索引直接报错，整个归并中断。
    seen_conv_ids = 本次处置已搬走的 conversationId 集合（跨库共用，防同一会话落两库）。
    """
    src = sqlite3.connect(src_db)
    dst = sqlite3.connect(dst_db)
    src.row_factory = sqlite3.Row
    dst.row_factory = sqlite3.Row
    skipped = []
    try:
        maps = {}          # 表名 → {原主键: 新主键}
        moved = 0
        for table in TABLES:
            if not (has_table(src, table) and has_table(dst, table)):
                continue
            scols = cols_of(src, table)
            dcols = cols_of(dst, table)
            # 目标列的口径（NOT NULL / 默认值）—— 源表缺的列要按目标口径补零值。
            dinfo = {r[1]: r for r in dst.execute("pragma table_info(%s)" % table)}
            pk = PK_OF[table]
            if pk not in scols or pk not in dcols:
                continue
            base = next_pk(dst, table, pk)
            mp = {}
            idx = 0
            for r in src.execute("select * from %s" % table):
                # 会话级去重：只有「本次真的要搬的会话」的数据才跟着搬。
                if table != "conversationlist" and "conv_id" in scols:
                    if r["conv_id"] not in maps.get("conversationlist", {}):
                        continue
                vals = []
                for col in dcols:
                    if col == pk:
                        vals.append(base + idx + 1)
                    elif col == "project_id":
                        vals.append(dst_pid)
                    elif col in REF_OF and col in scols:
                        ref_map = maps.get(REF_OF[col], {})
                        vals.append(ref_map.get(r[col], r[col]))
                    elif col in scols:
                        vals.append(r[col])
                    else:
                        vals.append(default_for(dinfo.get(col)))
                if table == "conversationlist" and "conversationId" in dcols:
                    cid = vals[dcols.index("conversationId")]
                    exists = dst.execute("select 1 from conversationlist where conversationId=? limit 1",
                                         (cid,)).fetchone()
                    if cid in seen_conv_ids or exists:
                        skipped.append(cid)
                        continue
                    seen_conv_ids.add(cid)
                dst.execute("insert into %s(%s) values(%s)"
                            % (table, ",".join(dcols), ",".join("?" * len(dcols))), vals)
                mp[r[pk]] = vals[dcols.index(pk)]
                idx += 1
            maps[table] = mp
            if table == "conversationlist":
                moved = len(mp)
        dst.commit()
        return moved, skipped
    except Exception:
        try:
            dst.rollback()
        except Exception:
            pass
        raise
    finally:
        src.close()
        dst.close()


def rename_legacy_columns(db_path):
    """老库列改名（与 C++ kProjectColumnRenames 一致）。返回实际改了几条。"""
    con = sqlite3.connect(db_path)
    n = 0
    try:
        for table, frm, to in COLUMN_RENAMES:
            if not has_table(con, table):
                continue
            cs = cols_of(con, table)
            if frm in cs and to not in cs:
                con.execute("alter table %s rename column %s to %s" % (table, frm, to))
                n += 1
        con.commit()
    finally:
        con.close()
    return n


def upsert_registry(reg_path, ws_id, pid, path, display_name, now_ms):
    """补/更新 projectlist 注册行。

    🔴 project_id 必须 = **库目录里的真实 pid**（DbManager 按 pid 定位 <root>/<ws>/<pid>/project.db）
       ⇒ 不能让 AUTOINCREMENT 自己分配（否则注册行指向一个不存在的库）。
    🔴 匹配按**规范 path**（正斜杠 + 忽略大小写）⇒ 老行写的是反斜杠形式时能命中并被就地改正，
       而不是再建一行 ⇒ 同一个项目出现两行 = 又变孤儿。
    返回 (pid, 是否新建)。
    """
    con = sqlite3.connect(reg_path)
    con.row_factory = sqlite3.Row
    try:
        want = normalize_path(path).lower()
        for r in con.execute("select project_id, path, path_key from projectlist"):
            if normalize_path(r["path"]).lower() == want:
                con.execute("update projectlist set workspace_id=?, path=?, path_key=?, display_name=? "
                            "where project_id=?",
                            (ws_id, path, path, display_name, r["project_id"]))
                con.commit()
                return r["project_id"], False
        used = con.execute("select project_id from projectlist where project_id=?", (pid,)).fetchone()
        if used:
            raise RuntimeError("project_id %s 已被别的项目占用，注册行无法落库" % pid)
        con.execute(
            "insert into projectlist(project_id, workspace_id, path, path_key, display_name, root_dir, "
            "session_count, created_at, last_open_at, missing) values(?,?,?,?,?,?,0,?,?,0)",
            (pid, ws_id, path, path, display_name, str(now_ms), now_ms, now_ms))
        con.commit()
        return pid, True
    finally:
        con.close()


def archive_dir(src_dir, trash_root, tag):
    """把库目录移进 .trash（保留数据，可回滚）。"""
    dst = os.path.join(trash_root, tag)
    if os.path.exists(dst):
        dst = dst + "_" + str(int(time.time()))
    shutil.move(src_dir, dst)
    return dst


def lib_weight(lib):
    """库的数据量权重（会话数优先，其次轮数）—— 归并时「数据多的那个」当目标。"""
    if not os.path.exists(lib["db"]):
        return 0
    n = 0
    try:
        con = sqlite3.connect(lib["db"])
        for t in ("conversationlist", "roundlist"):
            if has_table(con, t):
                n += con.execute("select count(*) from %s" % t).fetchone()[0] * 1000
        con.close()
    except Exception:
        pass
    return n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=r"<PROJECT_ROOT>\build\release\.memoc\workspace")
    ap.add_argument("--apply", action="store_true", help="真执行（默认 dry-run）")
    args = ap.parse_args()
    root = args.root
    reg = os.path.join(root, "registry.db")
    if not os.path.exists(reg):
        print("找不到 registry.db:", reg)
        return 1

    libs = scan(root)
    regd = registered_map(reg)
    reg_keys = {k for k in regd}
    print("扫描到项目库 %d 个；registry 已注册 %d 个\n" % (len(libs), len(regd)))

    # ---- 分组：key = 规范 path（正斜杠 + 小写）----
    groups = {}
    for lib in libs:
        raw = lib["meta"]["path"] or (lib["cwds"][0] if lib["cwds"] else "")
        key = normalize_path(raw).lower()
        groups.setdefault(key, []).append(lib)

    plan = []
    for key, members in sorted(groups.items()):
        # 目标库选取：① registry 里已注册该 path 的那个（pid 不变 ⇒ 外部引用不断）
        #             ② 否则取 project.path 与 key 一致的 ③ 再否则取数据量最多的。
        target = None
        if key in reg_keys:
            want_pid = str(regd[key]["project_id"])
            for l in members:
                if l["pid"] == want_pid:
                    target = l
                    break
        if target is None:
            for l in members:
                if l["meta"]["path"] and normalize_path(l["meta"]["path"]).lower() == key:
                    target = l
                    break
        if target is None:
            target = max(members, key=lambda l: (lib_weight(l), -int(l["pid"])))
        # 注册行的 path = 目标库里**会话 cwd 的众数**（原样：保留斜杠方向与大小写）。
        # 🔴 为什么用原样而不是「统一正斜杠」：程序 Locate() 把 cwd **原样**传给
        #    ensureProject（精确匹配 path_key，中间不做归一）⇒ 注册行必须与该库
        #    会话实际在用的 cwd 字符串**逐字一致**，否则程序下次 ensure 又会新建一个库。
        #    分组时才忽略斜杠/大小写差异（同一个目录不该算成两个项目）。
        canon = ""
        cnt = {}
        for l in [target] + members:
            for cwd in l["cwds"]:
                cnt[cwd] = cnt.get(cwd, 0) + 1
        if cnt:
            canon = max(cnt.items(), key=lambda kv: (kv[1], -list(cnt).index(kv[0])))[0]
        else:
            canon = target["meta"]["path"]
        for src in members:
            if src is target:
                continue
            plan.append({"action": "merge", "src": src, "dst": target, "key": key, "canon": canon})
        if canon and int(target["pid"]) != 0:
            plan.append({"action": "register", "lib": target, "key": key, "canon": canon})

    for p in plan:
        if p["action"] == "merge":
            s, d = p["src"], p["dst"]
            print("[归并] %s/%s → %s/%s   (规范 path=%s)" % (s["ws"], s["pid"], d["ws"], d["pid"], p["canon"]))
        else:
            l = p["lib"]
            name = os.path.basename(p["canon"]) or "未指定"
            known = "已注册" if p["key"] in regd else "新注册"
            print("[注册] ws=%s pid=%s path=%s  name=%s (%s)"
                  % (l["ws"], l["pid"], p["canon"], name, known))
    for lib in libs:
        if int(lib["pid"]) == 0:
            print("[未指定项目] ws=%s pid=0 ⇒ 不进 projectlist（系统默认库）" % lib["ws"])
        elif not lib["meta"]["path"] and not lib["cwds"]:
            print("[无项目] ws=%s pid=%s（无 path 无 cwd）" % (lib["ws"], lib["pid"]))

    if not args.apply:
        print("\n(dry-run) 未执行。加 --apply 真执行。")
        return 0

    # ---- 执行 ----
    stamp = time.strftime("%Y%m%d_%H%M%S")
    bk = backup(root, stamp)
    print("\n[备份] %s" % bk)
    now_ms = int(time.time() * 1000)
    trash = os.path.join(root, ".trash")

    merged = set()
    seen_conv_ids = set()
    merges = sorted([p for p in plan if p["action"] == "merge"],
                    key=lambda p: -lib_weight(p["src"]))
    for p in merges:
        s, d = p["src"], p["dst"]
        if (s["ws"], s["pid"]) in merged:
            continue
        moved, skipped = merge_library(s["db"], d["db"], int(d["pid"]), seen_conv_ids)
        archive_dir(s["dir"], trash, "merged_%s_%s_%s" % (s["ws"], s["pid"], stamp))
        merged.add((s["ws"], s["pid"]))
        print("[归并完成] %s/%s → %s/%s  搬走会话 %d 个%s"
              % (s["ws"], s["pid"], d["ws"], d["pid"], moved,
                 ("，跳过重名会话 " + ",".join(skipped)) if skipped else ""))

    for p in plan:
        if p["action"] != "register":
            continue
        l = p["lib"]
        path = p["canon"]
        name = os.path.basename(path) or "未指定"
        pid, is_new = upsert_registry(reg, int(l["ws"]), int(l["pid"]), path, name, now_ms)
        print("[注册完成] ws=%s pid=%s path=%s (new=%s)" % (l["ws"], pid, path, is_new))

    # ---- 旧 schema 库：列改名（其余迁移交给程序首次打开时自动完成）----
    for lib in libs:
        if (lib["ws"], lib["pid"]) in merged:
            continue
        db = lib["db"]
        if not os.path.exists(db):
            continue
        n = rename_legacy_columns(db)
        if n:
            print("[列改名] ws=%s pid=%s 改了 %d 列（旧 schema，其余迁移交给程序）" % (lib["ws"], lib["pid"], n))

    print("\n完成。备份在：%s" % bk)
    return 0


if __name__ == "__main__":
    sys.exit(main())
