# -*- coding: utf-8 -*-
"""B1a 对账的 C++ 词法层：字面量抽取、QueryCond 解析、SQL 渲染。"""
import re


# ============================================================ C++ 词法层
def lex_literals(text):
    """单遍扫描 C++ 源码，返回 (clean_text, literals)。

    clean_text : 注释被替换为空格的源码（字符串内容原样保留）—— 用于判断两个字面量
                 之间是否只有空白（C++ 隐式相邻拼接）。
    literals   : [(start, end, value)]，位置相对 clean_text。
    """
    clean = []
    lits = []
    pos = 0
    i, n = 0, len(text)

    def emit(chunk):
        nonlocal pos
        clean.append(chunk)
        pos += len(chunk)

    while i < n:
        c = text[i]
        # 行注释
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
            emit(" ")
            continue
        # 块注释
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                if text[i] == "\n":
                    emit("\n")
                i += 1
            i += 2
            emit(" ")
            continue
        # 原始字符串 R"delim(...)delim"
        if c == "R" and i + 1 < n and text[i + 1] == '"':
            j = i + 2
            delim = ""
            while j < n and text[j] != "(":
                delim += text[j]
                j += 1
            if j < n:
                end = text.find(")" + delim + '"', j)
                if end != -1:
                    raw = text[j + 1:end]
                    start = pos
                    emit('"' + raw + '"')
                    lits.append((start, pos, raw))
                    i = end + len(delim) + 2
                    continue
        # 普通字符串字面量
        if c == '"':
            start = pos
            j = i + 1
            buf = []
            while j < n:
                if text[j] == "\\" and j + 1 < n:
                    buf.append(text[j:j + 2])
                    j += 2
                    continue
                if text[j] == '"':
                    break
                buf.append(text[j])
                j += 1
            raw = "".join(buf)
            value = raw.replace('\\"', '"').replace("\\\\", "\\")
            chunk = '"' + value + '"'
            emit(chunk)
            lits.append((start, pos, value))
            i = j + 1
            continue
        # 字符字面量
        if c == "'":
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == "'":
                    break
                j += 1
            chunk = text[i:j + 1]
            emit(chunk)
            i = j + 1
            continue
        emit(c)
        i += 1
    return "".join(clean), lits


def mask_strings(text):
    """把字符串字面量内容替换成空格（长度不变）—— 用于大括号配平时不被字符串干扰。"""
    _, lits = lex_literals(text)
    out = list(text)
    for s, e, _v in lits:
        for k in range(s, min(e, len(out))):
            if out[k] != "\n":
                out[k] = " "
    return "".join(out)


def extract_sql_statements(text):
    """抽出源码里所有「整条 SQL 字面量」（已按 C++ 拼接规则还原运行时文本）。

    C++ 相邻字符串字面量在**只有空白间隔**时会隐式拼接；间隔是 '+' 时显式拼接。
    两种都算同一条 SQL。
    """
    clean, lits = lex_literals(text)
    groups = []
    i = 0
    while i < len(lits):
        _s0, e0, v0 = lits[i]
        parts = [v0]
        end = e0
        j = i + 1
        while j < len(lits):
            s1, e1, v1 = lits[j]
            gap = clean[end:s1]
            if gap.strip() in ("", "+"):
                parts.append(v1)
                end = e1
                j += 1
            else:
                break
        groups.append("".join(parts))
        i = j
    out = []
    for g in groups:
        if re.match(r"\s*(SELECT|INSERT|UPDATE|DELETE|WITH|PRAGMA)\b", g, re.I):
            out.append(g)
    return out


def extract_tail_fragments(text):
    """抽 `full += "..."` 形式的动态拼接片段（按源码出现顺序）。"""
    out = []
    for m in re.finditer(r'\b(?:full|sql)\s*\+=\s*"((?:[^"\\]|\\.)*)"', text):
        out.append(m.group(1))
    return out


def extract_function_body(text, marker):
    """取包含 marker 的函数体（按大括号配平，字符串内容已屏蔽）。"""
    i = text.find(marker)
    if i < 0:
        return None
    j = text.find("{", i)
    if j < 0:
        return None
    masked = mask_strings(text)
    depth = 0
    for k in range(j, len(masked)):
        if masked[k] == "{":
            depth += 1
        elif masked[k] == "}":
            depth -= 1
            if depth == 0:
                return text[j:k + 1]
    return None


def parse_query_cond(body):
    """从函数体里解析 db::QueryCond 的结构。"""
    m = re.search(r'cond\.table\s*=\s*"((?:[^"\\]|\\.)*)"', body or "")
    table = m.group(1) if m else None
    m = re.search(r'cond\.fields\s*=\s*"((?:[^"\\]|\\.)*)"', body or "")
    fields = m.group(1) if m else None
    wheres = []
    for mm in re.finditer(r'cond\.wheres\.push_back\(\{\s*"([^"]+)"\s*,\s*db::WhereItem::Op::(\w+)',
                          body or ""):
        wheres.append((mm.group(1), mm.group(2)))
    m = re.search(r'cond\.limit\s*=\s*(\d+)', body or "")
    limit = int(m.group(1)) if m else 0
    return {"table": table, "fields": fields, "wheres": wheres, "limit": limit}


_OP = {"Eq": "=", "Ne": "!=", "Lt": "<", "Le": "<=", "Gt": ">", "Ge": ">=",
       "Like": "LIKE", "NotLike": "NOT LIKE"}


def render_cond(cond, count_builder=False):
    """按 storage/db/db_query.cpp 的 buildSqlFromCond_ / Db::count 规则渲染 SQL。

    ⚠️ Db::count() **忽略 cond.fields**，硬编码 "count(*) AS cnt"。
    """
    fields = "count(*) AS cnt" if count_builder else (cond.get("fields") or "*")
    sql = f"SELECT {fields} FROM {cond['table']}"
    if cond["wheres"]:
        parts = []
        for f, op in cond["wheres"]:
            parts.append(f"{f} {_OP.get(op, op)} ?")
        sql += " WHERE " + " AND ".join(parts)
    if cond["limit"] > 0:
        sql += f" LIMIT {cond['limit']}"
    return sql
