# -*- coding: utf-8 -*-
"""B1a 对账的三层证据：①文本层 / ②拼接层 / ③结果层。"""
import glob
import os
import re
import sqlite3

from .common import OLD_REV, ROOT, bad, ok, old_text, read_worktree
from .checklist import (PAIRS, build_runtime_sql, check_tail_shape)
from .cpp_lex import (extract_function_body, extract_sql_statements,
                      extract_tail_fragments, parse_query_cond, render_cond)
from .cmp_utils import find_sql, norm_ws, sql_equal


# ============================================================ ① 文本层
def text_layer():
    print(f"\n[1] SQL 文本层（旧 midware 源码 @{OLD_REV}  vs  新 model 层源码）")
    for pair in PAIRS:
        label = pair["label"]
        ot = old_text(pair["old_file"])
        nt = read_worktree(pair["new_file"])
        if nt is None:
            bad(f"{label}: 新文件缺失 {pair['new_file']}")
            continue
        old_sqls = extract_sql_statements(ot)

        if pair["kind"] == "raw":
            probe = pair["probe"]
            o = find_sql(old_sqls, probe)
            n = find_sql(extract_sql_statements(nt), probe)
            if not o:
                bad(f"{label}: 旧源码里找不到该 SQL")
                continue
            if not n:
                bad(f"{label}: 新 model 层找不到该 SQL")
                continue
            same, why = sql_equal(o, n)
            if same:
                ok(f"{label}: SQL 文本一致", f"{why}（{len(o)} 字符）")
            else:
                bad(f"{label}: SQL 文本不一致")
                print(f"        旧: {norm_ws(o)}")
                print(f"        新: {norm_ws(n)}")
        else:
            o = find_sql(old_sqls, pair["old_probe"])
            if not o:
                bad(f"{label}: 旧源码里找不到该 SQL")
                continue
            body = extract_function_body(nt, pair["new_func"])
            if not body:
                bad(f"{label}: 新源码里找不到 {pair['new_func']}")
                continue
            cond = parse_query_cond(body)
            expect = pair["cond_expect"]
            if (cond["table"] != expect["table"] or cond["fields"] != expect["fields"]
                    or cond["wheres"] != expect["wheres"] or cond["limit"] != expect["limit"]):
                bad(f"{label}: 新实现 QueryCond 结构与期望不符")
                print(f"        期望: {expect}")
                print(f"        实际: {cond}")
                continue
            n = render_cond(cond, pair.get("count_builder", False))
            if pair.get("equiv") == "star_superset":
                # 已知差异：旧 SELECT id 一列 / 新 SELECT * 全列 —— 只比 id 列（结果层验证）
                old_id = re.search(r"SELECT\s+(id|conv_id)\s+FROM\s+conversationlist",
                                   norm_ws(o), re.I)
                new_star = re.search(r"SELECT\s+\*\s+FROM\s+conversationlist", norm_ws(n), re.I)
                if old_id and new_star:
                    ok(f"{label}: QueryCond 结构符合预期（新取 * 全列 / 旧取 id 单列 ⇒ 结果层比 id）")
                else:
                    bad(f"{label}: star 超集关系不成立")
            else:
                same, why = sql_equal(o, n)
                if same:
                    ok(f"{label}: SQL 文本一致", f"{why}（渲染自 QueryCond）")
                else:
                    bad(f"{label}: 渲染 SQL 与旧 SQL 不一致")
                    print(f"        旧: {norm_ws(o)}")
                    print(f"        新: {norm_ws(n)}")

        # 搬迁证明：旧 SQL 不应再留在 midware 侧（扫全部 midware 的 .cpp + .h）
        if o:
            needle = norm_ws(o).lower()
            still = []
            for cpp in glob.glob(os.path.join(ROOT, "src", "midware", "**", "*.cpp"),
                                 recursive=True) + \
                    glob.glob(os.path.join(ROOT, "src", "midware", "**", "*.h"),
                              recursive=True):
                rel = os.path.relpath(cpp, ROOT)
                for s in extract_sql_statements(read_worktree(rel) or ""):
                    if needle in norm_ws(s).lower():
                        still.append(rel)
                        break
            if still:
                bad(f"{label}: midware 侧仍残留该 SQL", ", ".join(sorted(set(still))))
            else:
                ok(f"{label}: midware 侧已无该 SQL（确实搬走了）")


# ============================================================ ② 拼接层
def tail_layer():
    print("\n[2] 动态拼接层（日志统一流的 WHERE/ORDER BY/LIMIT 尾巴片段）")
    pair = next(p for p in PAIRS if p.get("tail"))
    ot = old_text(pair["old_file"])
    nt = read_worktree(pair["new_file"])
    of = extract_tail_fragments(ot)
    nf = extract_tail_fragments(nt)
    err = check_tail_shape(of)
    if err:
        bad(f"旧侧尾巴片段形状异常：{err}")
    else:
        ok("旧侧尾巴片段形状正确", f"{len(of)} 段")
    err = check_tail_shape(nf)
    if err:
        bad(f"新侧尾巴片段形状异常：{err}")
    else:
        ok("新侧尾巴片段形状正确", f"{len(nf)} 段")
    if of == nf:
        ok("新旧尾巴片段逐条一致", " / ".join(x.strip() or "(空)" for x in nf))
    else:
        bad("新旧尾巴片段不一致")
        print(f"        旧: {of}")
        print(f"        新: {nf}")


# ============================================================ ③ 结果层
def find_project_dbs():
    base = os.path.join(ROOT, "build", "release", ".memoc", "workspace")
    out = []
    for p in glob.glob(os.path.join(base, "**", "project.db"), recursive=True):
        if os.sep + ".trash" + os.sep in p or os.sep + "trash" + os.sep in p:
            continue
        try:
            if os.path.getsize(p) > 0:
                out.append(p)
        except OSError:
            pass
    return sorted(set(out))


def _bind(kind, cid, rowid):
    if kind == "cid":
        return [cid]
    if kind == "rowid":
        return [rowid]
    if kind == "cid4":
        return [cid] * 4
    return [cid]


def _rowid_of(conn, cid):
    r = conn.execute("SELECT conv_id FROM conversationlist WHERE conversationId=? LIMIT 1",
                     (cid,)).fetchone()
    return r[0] if r else None


def result_layer():
    print("\n[3] 结果层（真实库：旧实现实际 SQL  vs  新实现实际 SQL，结果集必须完全相同）")
    dbs = find_project_dbs()
    if not dbs:
        bad("未找到真实 project.db（build/release/.memoc/workspace 下）")
        return
    print(f"  真实库 {len(dbs)} 个")

    # 预先抽好两侧 SQL
    prepared = []
    for pair in PAIRS:
        ot = old_text(pair["old_file"])
        nt = read_worktree(pair["new_file"])
        if nt is None:
            continue
        old_sqls = extract_sql_statements(ot)
        if pair["kind"] == "raw":
            o = find_sql(old_sqls, pair["probe"])
            n = find_sql(extract_sql_statements(nt), pair["probe"])
            tails_o = tails_n = None
        else:
            o = find_sql(old_sqls, pair["old_probe"])
            body = extract_function_body(nt, pair["new_func"])
            if not body:
                continue
            n = render_cond(parse_query_cond(body), pair.get("count_builder", False))
            tails_o = tails_n = None
        if pair.get("tail"):
            tails_o = extract_tail_fragments(ot)
            tails_n = extract_tail_fragments(nt)
            if check_tail_shape(tails_o) or check_tail_shape(tails_n):
                continue
        if not o or not n:
            continue
        prepared.append((pair, o, n, tails_o, tails_n))

    total_cmp = 0
    per_pair = {}
    for dbp in dbs:
        try:
            conn = sqlite3.connect(f"file:{dbp}?mode=ro", uri=True)
            conn.row_factory = sqlite3.Row
        except Exception as e:  # noqa: BLE001
            bad(f"打开库失败 {dbp}: {e}")
            continue
        tag = os.path.basename(os.path.dirname(dbp))
        try:
            cids = [r[0] for r in conn.execute(
                "SELECT conversationId FROM conversationlist ORDER BY conv_id DESC LIMIT 20")]
        except sqlite3.Error:
            conn.close()
            continue
        if not cids:
            conn.close()
            continue
        for pair, o, n, tails_o, tails_n in prepared:
            variants = pair.get("variants") or [None]
            for var in variants:
                if var is None:
                    old_sql, old_args = o, _bind(pair["bind"], "<cid>", 0)
                    new_sql, new_args = n, _bind(pair["bind"], "<cid>", 0)
                else:
                    old_sql, old_args = build_runtime_sql(o, tails_o, var["types"], var["max"])
                    new_sql, new_args = build_runtime_sql(n, tails_n, var["types"], var["max"])
                for cid in cids:
                    rowid = _rowid_of(conn, cid)
                    if pair["bind"] == "rowid":
                        if rowid is None:
                            continue
                        old_args = [rowid]
                        new_args = [rowid]
                    else:
                        old_args = [cid] * (old_sql.count("?"))
                        new_args = [cid] * (new_sql.count("?"))
                        if var is not None:
                            extra = list(var["types"])
                            if var["max"] > 0:
                                extra.append(var["max"])
                            old_args = [cid] * 4 + extra
                            new_args = [cid] * 4 + extra
                    cols = pair.get("compare_cols")
                    try:
                        a = conn.execute(old_sql, old_args).fetchall()
                        b = conn.execute(new_sql, new_args).fetchall()
                    except sqlite3.Error as e:
                        bad(f"{pair['label']} @pid{tag} cid={cid}: 查询失败 {e}")
                        continue
                    total_cmp += 1
                    per_pair[pair["label"]] = per_pair.get(pair["label"], 0) + 1
                    if len(a) != len(b):
                        bad(f"{pair['label']} @pid{tag} cid={cid}: 行数不同 old={len(a)} new={len(b)}")
                        continue
                    diff = None
                    for i, (ra, rb) in enumerate(zip(a, b)):
                        if cols:
                            ra = tuple(ra[k] for k in cols) if not isinstance(ra, dict) else ra
                            rb = tuple(rb[k] for k in cols) if not isinstance(rb, dict) else rb
                        if tuple(ra) != tuple(rb):
                            diff = (i, ra, rb)
                            break
                    if diff:
                        i, ra, rb = diff
                        bad(f"{pair['label']} @pid{tag} cid={cid}: 第 {i} 行字段不同")
                        print(f"        old={ra}")
                        print(f"        new={rb}")
        conn.close()

    if total_cmp:
        ok(f"结果集比对完成：{total_cmp} 组（旧新 SQL 在真实库上结果完全相同）")
        # 每条对账项都必须真的被比到 —— 防止某条被静默跳过而伪装成绿
        for pair in PAIRS:
            label = pair["label"]
            cnt = per_pair.get(label, 0)
            if cnt == 0:
                bad(f"结果层未覆盖：{label}（0 组样本）")
            else:
                print(f"        · {label}: {cnt} 组")
    else:
        bad("结果集比对：没有任何可比较的样本")
