# -*- coding: utf-8 -*-
"""verify_session_purge.py —— 删除会话 / 清空未指定项目 ⇒ 6 张表**真删** 的真实端到端验收。

需求（本轮）：删会话不能只改 conversationlist 的一行 —— messagelist / roundlist /
toolcalls / oplogs / subagentlist 里属于该会话的行必须一起删；「清空未指定项目」
必须把该分组（含旧版软删残留）的会话与数据一起清空。

验什么（全部从 SQLite 读，不猜）：
  P1 沙箱里放**真实库副本**（build/release/.memoc/workspace/1/0/project.db 的只读备份），
     里面有真实会话与真实子表行（消息/轮次/工具/日志）。
  P2 走**真 app + 真 bridge 命令** delete_session {project_id:0, conversation_id}：
     · 回包 ok=true
     · 该会话在 6 张表里的行全部消失（直接查表，不靠上层接口过滤）
     · **别的会话的行一行不动**（不许误删）
  P3 走真 bridge 命令 clear_inbox：
     · 回包 ok=true
     · 5 张子表行数归零、会话行归零（旧版软删残留也一起清）
  P4 重复 clear_inbox 不报错（幂等）。

三态：PASS(0) / FAIL(1) / INFRA_MISSING(2)。
跑法：python test/scripts/verify_session_purge.py [--keep]
约束：不修改 src/ 下任何代码；**不碰用户真实工作区** —— 真实库只**只读备份**到
      tmp/sbx_purge 隔离沙箱，全程只杀沙箱实例（按 ExecutablePath 过滤）。
"""

import argparse
import asyncio
import json
import os
import shutil
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402
from tasksteps_lib import (  # noqa: E402
    _attach,
    _cmd,
    _eval,
    bad,
    counts,
    infra,
    log,
    ok,
)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_purge")
CDP_PORT = 9356
# 真实「未指定项目」库（pid=0 ⇒ <root>/<wsId>/0/project.db）
REAL_DB = os.path.join(SRC, ".memoc", "workspace", "1", "0", "project.db")
SBX_DB = os.path.join(SBX, ".memoc", "workspace", "1", "0", "project.db")

# 会话数据的 5 张子表（+ conversationlist 会话行 = 6 张）
CHILD_TABLES = ("messagelist", "roundlist", "toolcalls", "oplogs", "subagentlist")

# 下发 bridge 命令：把回包挂到 window.__purgeRes 上（不破坏前端自己的 pending 路由）。
SEND_JS = (
    "(()=>{"
    "window.__purgeRes=null;"
    "if(!window.__purgeHooked){window.__purgeHooked=1;const o=window.onCppResult;"
    "window.onCppResult=function(r){window.__purgeRes=r;if(o){try{o(r);}catch(e){}}};}"
    "window.cppBridge(" + "%CMD%" + "," + "%PARAMS%" + ",'',String(Date.now()%1000000),'__global__');"
    "return 'sent';})()"
)
POLL_JS = "(()=>window.__purgeRes?JSON.stringify(window.__purgeRes):'null')()"


def backup_real_db():
    """把真实库**只读备份**成沙箱里的一份干净单文件（WAL 内容一并带过去）。

    不能直接 copy 文件：真实库开着 WAL（project.db-wal 有几 MB），
    只拷主库文件会丢掉 WAL 里未 checkpoint 的行 ⇒ 沙箱里数据是残的。
    """
    if not os.path.exists(REAL_DB):
        return False
    os.makedirs(os.path.dirname(SBX_DB), exist_ok=True)
    for suffix in ("-wal", "-shm"):
        stale = SBX_DB + suffix
        if os.path.exists(stale):
            os.remove(stale)
    src = sqlite3.connect("file:%s?mode=ro" % REAL_DB.replace("\\", "/"), uri=True)
    try:
        dst = sqlite3.connect(SBX_DB)
        try:
            src.backup(dst)
        finally:
            dst.close()
    finally:
        src.close()
    return os.path.exists(SBX_DB)


def read_db(path):
    """读沙箱库 → {'convs': {id: conversationId}, 'rows': {table: {convId: n}}, 'total': {table: n}}"""
    con = sqlite3.connect("file:%s?mode=ro" % path.replace("\\", "/"), uri=True)
    try:
        convs = {}
        for cid, rowid in con.execute("SELECT conversationId, conv_id FROM conversationlist"):
            convs[int(rowid)] = cid
        rows = {}
        total = {}
        for t in CHILD_TABLES:
            per = {}
            for conv_id, n in con.execute("SELECT convId, COUNT(*) FROM %s GROUP BY convId" % t):
                per[int(conv_id)] = n
            rows[t] = per
            total[t] = sum(per.values())
        return {"convs": convs, "rows": rows, "total": total}
    finally:
        con.close()


async def call_bridge(ws_url, cmd, params, timeout=25.0):
    """发一条 bridge 命令并等回包 → 回包 dict（超时返回 None）。"""
    import websockets
    js = SEND_JS.replace("%CMD%", json.dumps(cmd)).replace(
        "%PARAMS%", json.dumps(json.dumps(params, ensure_ascii=False)))
    ws = await websockets.connect(ws_url, max_size=16 * 1024 * 1024, ping_interval=None)
    try:
        sid = await _attach(ws)
        if not sid:
            return None
        v, e = await _eval(ws, sid, js, 100)
        if e:
            log("[cdp] 下发 %s 失败: %s" % (cmd, e))
            return None
        deadline = time.time() + timeout
        cid = 200
        while time.time() < deadline:
            cid += 1
            raw, err = await _eval(ws, sid, POLL_JS, cid)
            if err:
                return None
            if raw and raw != "null":
                try:
                    return json.loads(raw)
                except Exception as ex:  # noqa: BLE001
                    log("[cdp] 回包 JSON 解析失败: %s raw=%r" % (ex, raw[:200]))
                    return None
            await asyncio.sleep(0.3)
        log("[cdp] %s 超时未回包" % cmd)
        return None
    finally:
        await ws.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true", help="跑完不关 memoc（人工看 UI）")
    args = ap.parse_args()

    log("=== verify_session_purge（删会话 / 清空未指定项目 ⇒ 6 表真删）===")
    log("exe     = %s" % os.path.join(SBX, "memoc.exe"))
    log("real db = %s（只读备份进沙箱）" % REAL_DB)

    if not sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT):
        infra("R0 端口 %d 未被占用" % CDP_PORT, "残留实例未清干净 —— 新实例无法绑 CDP")
        return 2
    sandbox_lib.make_sandbox(SRC, SBX, CDP_PORT)
    if not backup_real_db():
        infra("P1 真实库副本", "真实库不存在: %s" % REAL_DB)
        return 2
    before = read_db(SBX_DB)
    log("[db] 副本装载：会话 %d 个，子表行 %s"
        % (len(before["convs"]), {t: before["total"][t] for t in CHILD_TABLES}))
    if not before["convs"] or not any(before["total"][t] for t in CHILD_TABLES):
        infra("P1 真实库副本有数据", "副本里没有会话/子表行，验不了")
        return 2
    ok("P1 真实库副本已装载", "会话 %d 个 / 行 %s"
       % (len(before["convs"]), {t: before["total"][t] for t in CHILD_TABLES}))

    proc = sandbox_lib.start_app(SBX)
    log("[memoc] 启动 pid=%d" % proc.pid)
    try:
        ready, ws_url, why = sandbox_lib.wait_cdp(CDP_PORT, 45.0, proc)
        if not ready:
            infra("R0 CDP 就绪", why)
            return 2
        ok("R0 CDP 就绪", why)
        time.sleep(3.0)

        # ---- 挑一个「子表行最多」的会话当删除目标 ----
        target_id, target_n = None, -1
        for conv_id, per in before["rows"]["messagelist"].items():
            n = sum(before["rows"][t].get(conv_id, 0) for t in CHILD_TABLES)
            if n > target_n:
                target_id, target_n = conv_id, n
        if target_id is None or target_id not in before["convs"]:
            infra("P2 选删除目标", "没有带子表行的会话")
            return 2
        target_cid = before["convs"][target_id]
        log("[db] 删除目标 = convId=%d (%s)，子表行合计 %d"
            % (target_id, target_cid, target_n))

        # ---- P2：delete_session ----
        res = asyncio.run(call_bridge(ws_url, "delete_session",
                                       {"project_id": 0, "conversation_id": target_cid}))
        if not res:
            bad("P2 delete_session 回包", "没等到回包")
            return 1
        if not res.get("ok"):
            bad("P2 delete_session 回包", "ok=false: %s" % json.dumps(res, ensure_ascii=False))
            return 1
        ok("P2 delete_session 回包 ok", "conversation_id=%s" % target_cid)

        time.sleep(1.0)
        after = read_db(SBX_DB)
        # 6 张表：目标会话的行必须归零
        for t in CHILD_TABLES:
            n = after["rows"][t].get(target_id, 0)
            if n:
                bad("P2 %s 残留" % t, "convId=%d 还有 %d 行" % (target_id, n))
            else:
                ok("P2 %s 已清空" % t, "convId=%d 残留 0 行" % target_id)
        if target_id in after["convs"]:
            bad("P2 conversationlist 残留", "convId=%d 还在" % target_id)
        else:
            ok("P2 conversationlist 已清空", "convId=%d 行已删" % target_id)
        # 别的会话不许被动
        others = {c: n for c, n in before["rows"]["messagelist"].items() if c != target_id}
        kept = sum(1 for c, n in others.items() if after["rows"]["messagelist"].get(c, 0) == n)
        if kept == len(others):
            ok("P2 别的会话未受影响", "%d/%d 个会话消息数不变" % (kept, len(others)))
        else:
            bad("P2 别的会话未受影响", "%d/%d 不变" % (kept, len(others)))

        # ---- P3：clear_inbox ----
        res = asyncio.run(call_bridge(ws_url, "clear_inbox", {}))
        if not res:
            bad("P3 clear_inbox 回包", "没等到回包")
            return 1
        if not res.get("ok"):
            bad("P3 clear_inbox 回包", "ok=false: %s" % json.dumps(res, ensure_ascii=False))
            return 1
        ok("P3 clear_inbox 回包 ok", "deleted=%s failed=%s"
           % (res.get("deleted"), res.get("failed")))

        time.sleep(1.0)
        final = read_db(SBX_DB)
        for t in CHILD_TABLES:
            n = final["total"][t]
            if n:
                bad("P3 %s 未清空" % t, "还剩 %d 行" % n)
            else:
                ok("P3 %s 清空" % t, "0 行")
        left = [c for c in final["convs"] if c in before["convs"]]
        if left:
            bad("P3 conversationlist 未清空", "还剩旧会话 %d 个: %s" % (len(left), left[:5]))
        else:
            ok("P3 conversationlist 清空", "旧会话行全部消失")

        # ---- P4：重复清空不报错 ----
        res = asyncio.run(call_bridge(ws_url, "clear_inbox", {}))
        if not res or not res.get("ok"):
            bad("P4 重复 clear_inbox", "回包=%s" % json.dumps(res, ensure_ascii=False)[:200])
        else:
            ok("P4 重复 clear_inbox 幂等", "deleted=%s failed=%s"
               % (res.get("deleted"), res.get("failed")))
        return 0
    finally:
        if not args.keep:
            sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


if __name__ == "__main__":
    rc = main()
    _p, _f, _i = counts()
    log("== verify_session_purge: PASS=%d FAIL=%d INFRA_MISSING=%d ==" % (_p, _f, _i))
    if _f:
        sys.exit(1)
    sys.exit(2 if _i else 0)
