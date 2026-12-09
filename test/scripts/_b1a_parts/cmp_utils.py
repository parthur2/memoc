# -*- coding: utf-8 -*-
"""B1a 对账的比较工具：空白/列名归一、SQL 等价判定、按 probe 找 SQL。"""
import re


# ============================================================ 比较工具
def norm_ws(s):
    """归一化空白：压空白 + 去掉操作符两侧空白（SQL 语义不依赖空白）。"""
    s = re.sub(r"\s+", " ", s).strip()
    s = re.sub(r"\s*([=<>,()])\s*", r"\1", s)
    return s


# 🔴 列名口径规范化（2026-10-28）：全库列名统一成「表名_字段名」风格
#    （conversationlist.id → conv_id、messagelist.id → msg_id、roundlist.id → round_id、
#      toolcalls.id → toolcall_id、oplogs.id → oplog_id；convId → conv_id、messageId → msg_id）。
#    本闸门比的是「旧 commit 的 SQL」vs「新源码的 SQL」—— 机械改名**不改变语义**，
#    但会让逐字比对变红 ⇒ 比对前把**两边**的旧列名归一成新口径（等价变换）。
#    ⚠️ 若将来**有意**改这些 SQL 的语义（如改 WHERE 条件），本规范化不会掩盖 —— 仍会变红。
_RENAME = [
    (r"\bconversationlist\.id\b", "conversationlist.conv_id"),
    (r"\bconvId\b", "conv_id"),
    (r"\bmessageId\b", "msg_id"),
]


def norm_col_names(s):
    """把旧列名归一成新口径（等价变换：只改列名，不改结构/条件/常量）。

    覆盖四种写法：
      ① 表名限定：conversationlist.id → conversationlist.conv_id
      ② 驼峰列名：convId → conv_id、messageId → msg_id
      ③ 别名限定：FROM messagelist m ⇒ m.id → m.msg_id（别名从 FROM 子句推）
      ④ 裸列名：FROM messagelist WHERE id ⇒ WHERE msg_id
    """
    out = s
    # ① 表名限定
    for tbl, newcol in (("messagelist", "msg_id"), ("conversationlist", "conv_id"),
                        ("roundlist", "round_id"), ("toolcalls", "toolcall_id"),
                        ("oplogs", "oplog_id"), ("messagequeuelist", "msgqueue_id")):
        out = re.sub(r"\b%s\.id\b" % tbl, "%s.%s" % (tbl, newcol), out)
    # ② 驼峰列名
    out = re.sub(r"\bconvId\b", "conv_id", out)
    out = re.sub(r"\bmessageId\b", "msg_id", out)
    # ③ 别名限定：FROM messagelist m ⇒ m.id → m.msg_id
    alias_map = {}
    for m in re.finditer(r"\b(?:FROM|JOIN)\s+(\w+)\s+(\w+)\b", out):
        tbl, alias = m.group(1), m.group(2)
        newcol = {"messagelist": "msg_id", "conversationlist": "conv_id",
                  "roundlist": "round_id", "toolcalls": "toolcall_id",
                  "oplogs": "oplog_id", "messagequeuelist": "msgqueue_id"}.get(tbl)
        if newcol and alias.lower() not in ("where", "join", "on", "and", "or"):
            alias_map[alias] = newcol
    for alias, newcol in alias_map.items():
        out = re.sub(r"\b%s\.id\b" % re.escape(alias), "%s.%s" % (alias, newcol), out)
    # ④ 裸列名（紧跟 FROM <表> 之后）
    for tbl, newcol in (("messagelist", "msg_id"), ("conversationlist", "conv_id"),
                        ("roundlist", "round_id"), ("toolcalls", "toolcall_id"),
                        ("oplogs", "oplog_id"), ("messagequeuelist", "msgqueue_id")):
        out = re.sub(r"\bFROM\s+%s\s+WHERE\s+id\b" % tbl,
                     "FROM %s WHERE %s" % (tbl, newcol), out)
        # 子查询里的裸 id：SELECT id FROM <表> ⇒ SELECT <新列> FROM <表>
        out = re.sub(r"\bSELECT\s+id\s+FROM\s+%s\b" % tbl,
                     "SELECT %s FROM %s" % (newcol, tbl), out)
        # ORDER BY 里的裸 id：保留中间的其它条件（分组必须带回，否则会把 WHERE 整段吃掉）。
        out = re.sub(r"\bFROM\s+%s\b([^;]*?)\bORDER\s+BY\s+id\b" % tbl,
                     lambda m, t=tbl, c=newcol: "FROM %s%sORDER BY %s" % (t, m.group(1), c), out)
    return out


def sql_equal(a, b):
    """返回 (是否等价, 说明)。"""
    na, nb = norm_ws(norm_col_names(a)), norm_ws(norm_col_names(b))
    if na == nb:
        return True, "逐字一致（空白归一后）"
    if na.lower() == nb.lower():
        return True, "仅 SQL 关键字大小写不同"
    return False, "文本不一致"


def alias_map_from(sqls):
    """从一组 SQL 里学「别名 → 新列名」映射（FROM/JOIN <表> <别名>）。

    🔴 probe 片段本身常只含 `m.id`（别名限定）而没有 FROM 子句 ⇒ 别名要从**候选 SQL**
    里推出来，才能把 probe 的 `m.id` 规范化成 `m.msg_id`。
    """
    out = {}
    for s in sqls:
        for m in re.finditer(r"\b(?:FROM|JOIN)\s+(\w+)\s+(\w+)\b", s):
            tbl, alias = m.group(1), m.group(2)
            newcol = {"messagelist": "msg_id", "conversationlist": "conv_id",
                      "roundlist": "round_id", "toolcalls": "toolcall_id",
                      "oplogs": "oplog_id", "messagequeuelist": "msgqueue_id"}.get(tbl)
            if newcol and alias.lower() not in ("where", "join", "on", "and", "or",
                                                "select", "from", "left", "inner",
                                                "group", "order", "limit"):
                out[alias] = newcol
    return out


def apply_alias_map(s, amap):
    """按别名映射把 `m.id` 改成 `m.msg_id`。"""
    out = s
    for alias, newcol in amap.items():
        out = re.sub(r"\b%s\.id\b" % re.escape(alias), "%s.%s" % (alias, newcol), out)
    return out


def find_sql(sqls, probe):
    """按 probe 片段在 SQL 列表里找一条。

    🔴 列名统一后，旧 commit 的 SQL 用旧列名（id / convId / messageId），
    新源码的 SQL 用新列名（conv_id / msg_id）⇒ 同一份 probe 在两侧字面不同。
    ⇒ 用两侧各自的别名映射把 probe 规范化后再匹配（别名限定与驼峰两种写法都覆盖）。
    规范化是等价变换（只改列名）⇒ 不影响「找的是同一条 SQL」这件事。
    """
    amap = alias_map_from(sqls)
    keys = [probe, norm_col_names(probe), apply_alias_map(norm_col_names(probe), amap)]
    for key in keys:
        hits = [s for s in sqls if key in s]
        if hits:
            return hits[0]
    p = keys[-1]
    hits = [s for s in sqls if p in norm_col_names(s)]
    return hits[0] if hits else None
