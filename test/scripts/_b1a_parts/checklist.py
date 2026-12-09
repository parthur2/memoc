# -*- coding: utf-8 -*-
"""B1a 对账清单（PAIRS）与运行时 SQL 拼接（尾巴片段）。"""

# ============================================================ 对账清单
OLD_MSG = "src/midware/_util/midware_storage_message.cpp"
OLD_IMPL = "src/midware/_util/midware_storage_impl.h"
NEW_LOG = "src/storage/model/read_model/log_read_model.cpp"
NEW_TREE = "src/storage/model/read_model/tree_read_model.cpp"
NEW_MSG_MODEL = "src/storage/model/project/message/message_model.cpp"
NEW_SESSION_MODEL = "src/storage/model/project/session/session_model.cpp"
NEW_ROUND_MODEL = "src/storage/model/project/round/round_model.cpp"

PAIRS = [
    {
        "label": "日志统一流(4表UNION)",
        "kind": "raw",
        "old_file": OLD_MSG,
        "new_file": NEW_LOG,
        "probe": "SELECT log_type, content, ts_ms, round_no, status, tool_name",
        "tail": True,
        "bind": "cid4",
        "variants": [
            {"types": [], "max": 0},
            {"types": ["tool", "think"], "max": 1000},
        ],
    },
    {
        "label": "会话树-消息",
        "kind": "raw",
        "old_file": OLD_MSG,
        "new_file": NEW_TREE,
        "probe": "SELECT m.id, m.model_id, m.message, m.summary, m.tasksteps",
        "bind": "cid",
    },
    {
        "label": "会话树-轮次",
        "kind": "raw",
        "old_file": OLD_MSG,
        "new_file": NEW_TREE,
        "probe": "SELECT r.id, r.messageId, r.subid, r.model_id, r.systemmsg",
        "bind": "cid",
    },
    {
        "label": "会话树-工具",
        "kind": "raw",
        "old_file": OLD_MSG,
        "new_file": NEW_TREE,
        "probe": "SELECT t.id, t.messageId, t.roundid, t.tool_name",
        "bind": "cid",
    },
    {
        "label": "会话树-事件",
        "kind": "raw",
        "old_file": OLD_MSG,
        "new_file": NEW_TREE,
        "probe": "SELECT o.id, o.messageId, o.roundid, o.logtype, o.content",
        "bind": "cid",
    },
    {
        "label": "最近tasksteps",
        "kind": "raw",
        "old_file": OLD_MSG,
        "new_file": NEW_MSG_MODEL,
        "probe": "SELECT tasksteps FROM messagelist WHERE convId=",
        "bind": "cid",
    },
    {
        "label": "会话行号解析(cid→行号)",
        "kind": "cond",
        "old_file": OLD_IMPL,
        "new_file": NEW_SESSION_MODEL,
        "old_probe": "SELECT id FROM conversationlist WHERE conversationId=? LIMIT 1",
        "new_func": "SessionModel::findByConversation",
        "cond_expect": {"table": "conversationlist", "fields": "*",
                        "wheres": [("conversationId", "Eq")], "limit": 1},
        "bind": "cid",
        "compare_cols": ["conv_id"],
        # 旧实现只 SELECT id 一列；新实现 SELECT * 后由 ConversationRow::fromRawRow 取 id。
        # ⇒ 文本不等价是**已知且刻意**的（返回列是超集），等价性由结果层证明。
        "equiv": "star_superset",
    },
    {
        "label": "会话轮次数(countRounds)",
        "kind": "cond",
        "old_file": OLD_MSG,
        "new_file": NEW_ROUND_MODEL,
        "old_probe": "SELECT COUNT(*) AS cnt FROM roundlist WHERE convId=?",
        "new_func": "RoundModel::countAllByConv",
        "cond_expect": {"table": "roundlist", "fields": "count(*) AS cnt",
                        "wheres": [("conv_id", "Eq")], "limit": 0},
        "count_builder": True,
        "bind": "rowid",
    },
]


def build_runtime_sql(base, tails, types, max_rows):
    """按 C++ 侧同样的规则拼出运行时 SQL（尾巴片段来自各自一侧的源码）。"""
    sql = base
    params = []
    if types:
        sql += tails[0]              # " WHERE log_type IN ("
        for i, t in enumerate(types):
            if i:
                sql += tails[1]      # ","
            sql += tails[2]          # "?"
            params.append(t)
        sql += tails[3]              # ")"
    sql += tails[4]                  # " ORDER BY ..."
    if max_rows > 0:
        sql += tails[5]              # " LIMIT ?"
        params.append(max_rows)
    return sql, params


TAIL_SHAPE = [
    (" WHERE log_type IN (",),
    (",",),
    ("?",),
    (")",),
    (" ORDER BY ",),
    (" LIMIT ?",),
]


def check_tail_shape(frags):
    if len(frags) != len(TAIL_SHAPE):
        return f"片段数 {len(frags)} != 期望 {len(TAIL_SHAPE)}"
    for got, (want,) in zip(frags, TAIL_SHAPE):
        if not got.startswith(want):
            return f"片段形状不符：{got!r} 不以 {want!r} 开头"
    return None
