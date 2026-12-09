# -*- coding: utf-8 -*-
"""
test/scripts/verify_runtime_delivery.py —— 「真实产出」验证（隔离沙箱，不需要真 LLM）。

对应 v1.15.3 两项产出缺陷的回归闸门 —— 只看**落库/发给 LLM 的真实字节**，不看脚本自评：

  A. 工作目录（project_dir）
     场景：会话挂在默认项目上，用户在 Composer 里选了另一个项目（运行时从 registry 动态挑）。
     断言：发给 LLM 的 system 里「项目/工作目录：」一行 == registry 里该项目的 path。
     旧行为：恒为 <exeDir>/workspace/default（全局单值兜底，与会话项目无关）。

  B. roundlist 输入顺序（历史 user/assistant 对不得反转）
     场景：会话里已有一轮历史（user1/assistant1 在 messagelist 里），再发第二问 ——
           历史由 session_store::load 从库里读回（走 ProjectDb::listMessages 的
           「DESC 取最近 N 轮」分支，即被改坏的那条）。
     断言：①发给 LLM 的 messages 里历史顺序为 user1 → assistant1 → user2（旧行为：
              整条 reverse 把每对颠倒 ⇒ 上一轮 assistant 正文抢到「任务：」首位）
           ②roundlist.usermsg = **本轮送进模型的完整输入上下文**（不含 system）：
              历史 user/assistant + 本轮 user 都在里面（库里可直接复盘「这一轮喂了什么」）

隔离：全程在 tmp/sbx_rel（build/release 的副本）里跑，**绝不写用户工作区**。
用法：python test/scripts/verify_runtime_delivery.py     （退出码 = 失败数）
"""
import os, sys, re, glob, json, time, shutil, sqlite3, asyncio, urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sandbox_lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "build", "release")
SBX = os.path.join(ROOT, "tmp", "sbx_rel")
WS = os.path.join(SBX, ".memoc", "workspace")      # registry / project.db 所在
WSDIR = os.path.join(SBX, "workspace")             # 项目工作目录（app 以 exe 同级为准）
REG = os.path.join(WS, "registry.db")
# 🔴 必须用**沙箱专用端口**，绝不能写 9222：
#    9222 是用户正式实例的默认 CDP 端口 —— 用户 app 正开着时，
#    ① 沙箱实例绑不上这个端口；② 闸门会**连上用户的真实 app**，
#    把 chat_start 发给用户实例 ⇒ 测试会话落进**用户真实 project.db**（污染），
#    而断言读的是沙箱 ⇒ 空 ⇒ 假红（还表现为「重跑即翻转」的抖动）。
#    另：别处所有沙箱闸门都遵守这条（9333/9334/…/9388，各带注释「避开 9222」）。
CDP_PORT = 9368
# ⚠ 项目 id **不能写死**：registry 是从用户真实工作区拷来的，id 会漂移
#   （原来写死 14，早已不存在 ⇒ 期望值算成 None ⇒ 断言必假失败）。改为运行时挑。
USER1, ASST1, USER2 = "第一轮用户问题AAA", "第一轮助手回答BBB", "第二轮提问CCC"
CID_WD, CID_PROBE, CID_RND = "e2e-wd-1", "e2e-probe", "e2e-rnd-real"

FAILS = []


def check(name, ok, detail=""):
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f"  [{detail}]" if detail else ""))
    if not ok:
        FAILS.append(name)
    return ok


# ---------------- 沙箱生命周期 ----------------
# 复制 / 改写项目路径 / 启动 / 杀进程统一走共享底座 sandbox_lib（别再各写各的：
# 历史上这份拷贝里的 kill 只杀 memoc.exe，漏了 CEF 的 node.exe 子进程 ⇒ 它锁着沙箱里的
# node.exe ⇒ rmtree 静默失败 ⇒ 下一次 copytree 撞「WinError 183 目录已存在」）。

def make_sandbox():
    print("==== A/B 真实产出（隔离沙箱）====")
    sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)
    sandbox_lib.kill_sandbox(SBX)
    # 🔴 忽略 cefdata*：那是 CEF 的**运行时 profile**（Cookies / Sessions / Tabs），
    #    沙箱里由 app 自己新建，拷过去毫无意义；而**用户的 app 正开着**时这些文件被 CEF
    #    独占锁定（不开共享）⇒ copytree 直接 WinError 32「另一个程序正在使用此文件」⇒
    #    闸门假红（且表现为「重跑即翻转」的抖动）。sandbox_lib.make_sandbox 也是这么忽略的。
    shutil.copytree(SRC, SBX,
                    ignore=shutil.ignore_patterns("logs", "cefdata*"),
                    dirs_exist_ok=True)
    os.makedirs(os.path.join(SBX, "logs"), exist_ok=True)
    rewrite_project_paths()
    print(f"  沙箱 = {SBX}")


def rewrite_project_paths():
    """把 registry 里每个项目的 path / path_key 改写到**沙箱内**。

    🔴 不改写的话，registry 里存的是 build/release/workspace/... ⇒ 沙箱实例会把
    会话 / 消息 / 轮次写进**用户的真实工作区**（隔离失效），而且断言里的
    「会话选中项目路径」与实际落库位置对不上。
    ⚠ path_key 必须一起改：项目是按 path_key 查的（project_model.cpp: ensure() 用
    WHERE path_key = abs_path），而 path_key 的取值就等于 path（见 ensure() 的插入）。
    只改 path 不改 path_key ⇒ 按新 path 查不到 ⇒ chat_start 带的 project_id 落不了地。
    """
    if not os.path.exists(REG):
        return
    con = sqlite3.connect(REG)
    try:
        rows = con.execute("SELECT project_id, display_name FROM projectlist").fetchall()
        for pid, name in rows:
            d = os.path.join(WSDIR, name)
            os.makedirs(d, exist_ok=True)
            con.execute("UPDATE projectlist SET path=?, path_key=? WHERE project_id=?",
                        (d, d, pid))
        # 🔴 同时把沙箱实例的 CDP 端口改成本闸门专用端口：
        #    registry 是从用户真实库拷来的 ⇒ webview.cdp_port 还是**用户的 9222** ⇒
        #    沙箱 app 会去抢 9222（用户 app 已占）⇒ 沙箱根本不开这个端口 ⇒ 闸门连不上。
        #    （sandbox_lib.make_sandbox 也是这么写的：agent_config 里改写 webview.cdp_port。）
        now_ms = int(time.time() * 1000)
        con.execute("INSERT INTO agent_config(keypath, keyname, val, createtime, lastupdate) "
                    "VALUES('webview','cdp_port',?,?,?) "
                    "ON CONFLICT(keypath, keyname) DO UPDATE SET val=excluded.val",
                    (str(CDP_PORT), now_ms, now_ms))
        con.commit()
    finally:
        con.close()


def pick_proj_id():
    """动态挑一个**非 default** 的项目做「用户本次选中的项目」。

    🔴 不能写死 id：registry 是从用户真实工作区拷来的，项目 id 会漂移
    （写死的 14 早已不存在 ⇒ 期望值算成 None，断言必假失败）。
    """
    if not os.path.exists(REG):
        return None
    con = sqlite3.connect(REG)
    try:
        rows = con.execute("SELECT project_id, display_name FROM projectlist "
                           "ORDER BY project_id").fetchall()
    finally:
        con.close()
    for pid, name in rows:
        if (name or "").lower() != "default":
            return pid
    return rows[0][0] if rows else None


def project_path(pid):
    if not os.path.exists(REG):
        return None
    con = sqlite3.connect(REG)
    try:
        r = con.execute("SELECT path FROM projectlist WHERE project_id=?", (pid,)).fetchone()
        return r[0] if r else None
    finally:
        con.close()


# ---------------- CDP 驱动 ----------------

async def launch():
    import websockets
    proc = sandbox_lib.start_app(SBX)   # 统一底座：cwd=沙箱 + 软件渲染（沙箱无 GPU）
    host = None
    for _ in range(45):
        for h in ("::1", "127.0.0.1", "localhost"):
            try:
                urllib.request.urlopen(f"http://{h}:{CDP_PORT}/json/version", timeout=2).read()
                host = h
                break
            except Exception:
                pass
        if host:
            break
        time.sleep(1)
    if not host:
        proc.terminate()
        return proc, None, None
    data = json.loads(urllib.request.urlopen(f"http://{host}:{CDP_PORT}/json/list", timeout=5).read())
    page = next(t for t in data if t.get("type") == "page" and "devtools" not in (t.get("url") or ""))
    # 🔴 护栏：连到的必须**是沙箱实例**（gui_long_cdp.launch_app 也是这么判的）。
    #    端口被别的实例占着时，页面 URL 会指向别处 ⇒ 这里必须**大声失败**，
    #    而不是继续把 chat_start 发给别人的 app（那会污染对方的真实工作区）。
    if SBX.replace("\\", "/") not in (page.get("url") or "").replace("\\", "/"):
        proc.terminate()
        print(f"[FAIL] CDP 连到的不是沙箱实例: {page.get('url')}（期望含 {SBX}）")
        return proc, None, None
    ws = await websockets.connect(page["webSocketDebuggerUrl"], max_size=64 * 1024 * 1024,
                                  ping_interval=None)
    n = [0]

    async def ev(expr):
        n[0] += 1
        await ws.send(json.dumps({"id": n[0], "method": "Runtime.evaluate",
                                  "params": {"expression": expr, "returnByValue": True,
                                             "awaitPromise": True}}))
        while True:
            m = json.loads(await ws.recv())
            if m.get("id") == n[0]:
                return (m.get("result") or {}).get("result", {}).get("value")

    return proc, ws, ev


def call(cmd, content, extra, req, sid):
    esc = content.replace("\\", "\\\\").replace("'", "\\'")
    return (f"window.cppBridge('{cmd}','{esc}','{extra}','{req}','{sid}')")


# ---------------- 库路径工具 ----------------

def all_dbs():
    return sorted(glob.glob(os.path.join(WS, "*", "*", "project.db")))


def conv_row(db, cid):
    con = sqlite3.connect(db)
    try:
        return con.execute("SELECT conv_id, project_id FROM conversationlist WHERE conversationId=?",
                           (cid,)).fetchone()
    finally:
        con.close()


def seed_history(db, pid):
    """预置一个「既有会话」（含一轮历史），供 create_session 命中并 load 回历史。"""
    con = sqlite3.connect(db)
    now = int(time.time() * 1000)
    con.execute("INSERT INTO conversationlist (project_id, conversationId, title, config, "
                "createtime, lastupdate, parent_id, is_delete, status) VALUES (?,?,?,?,?,?,0,0,0)",
                (pid, CID_RND, "回归验证会话", "{}", now, now))
    conv = con.execute("SELECT conv_id FROM conversationlist WHERE conversationId=?", (CID_RND,)).fetchone()[0]
    con.execute("INSERT INTO messagelist (project_id, model_id, agent_id, conv_id, message, result, "
                "createtime, lastupdate, runstatus) VALUES (?,0,0,?,?,?,?,?,1)",
                (pid, conv, USER1, ASST1, now, now))
    con.commit()
    con.close()
    return conv


def workdir_in_logs():
    """从沙箱 llm 请求日志里抓「项目/工作目录：」的实际值。

    ⚠ 不能正则扫原文：request_body 是 JSON 字符串，Windows 路径的反斜杠在日志里被转义
    （D:\\ai\\... 落盘成 D:\\\\ai\\\\...），正则一遇反斜杠就截断 —— 曾把整条路径读成 'D:'。
    正确做法 = 逐行 json.loads → request_body 二次 json.loads → 取 messages 文本再匹配。
    """
    vals = set()
    pat = re.compile(r"项目/工作目录：([^\r\n]+)")
    for f in glob.glob(os.path.join(SBX, "logs", "llm_request_*.jsonl")):
        with open(f, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                if not line.strip():
                    continue
                try:
                    o = json.loads(line)
                except Exception:
                    continue
                rb = o.get("request_body")
                if not rb:
                    continue
                if isinstance(rb, str):
                    try:
                        rb = json.loads(rb)
                    except Exception:
                        continue
                if not isinstance(rb, dict):
                    continue
                for m in rb.get("messages") or []:
                    c = m.get("content")
                    if isinstance(c, list):
                        c = "\n".join(str(x.get("text", "")) for x in c if isinstance(x, dict))
                    if not isinstance(c, str):
                        continue
                    for mm in pat.finditer(c):
                        vals.add(mm.group(1).strip())
    return vals


# ---------------- 两个用例 ----------------

async def case_a(ev):
    proj_id = pick_proj_id()
    if not proj_id:
        check("A. 发给 LLM 的工作目录 == 会话选中项目路径", False, "registry 里没有项目")
        return
    await ev(call("create_session", "", "", "301", CID_WD))
    await asyncio.sleep(3)
    # 带上「本次提问选中的项目」，即便会话本身挂在默认项目
    await ev(call("chat_start", "工作目录验证", '{\\"project_id\\":%d}' % proj_id, "302", CID_WD))
    await asyncio.sleep(7)
    want = project_path(proj_id)
    got = workdir_in_logs()
    ok = bool(want) and any(v.replace("/", "\\") == want.replace("/", "\\") or v == want for v in got)
    check("A. 发给 LLM 的工作目录 == 会话选中项目路径", ok,
          f"期望 {want} / 实际 {sorted(got)}")


def case_b(ev):
    for d in all_dbs():
        row = conv_row(d, CID_WD)
        if row:
            return d, row[1]
    check("B. roundlist 历史顺序（任务：未被 assistant 抢占）", False, "沙箱无会话库")
    return None


def llm_request_messages(cid_prefix):
    """从沙箱 LLM 请求日志里取该会话**首个**请求的 messages 数组（按 uuid 前缀匹配文件）。"""
    for f in sorted(glob.glob(os.path.join(SBX, "logs", "llm_request_*.jsonl"))):
        if cid_prefix not in os.path.basename(f):
            continue
        for line in open(f, encoding="utf-8", errors="replace"):
            if not line.strip():
                continue
            try:
                o = json.loads(line)
            except Exception:
                continue
            rb = o.get("request_body")
            if not rb:
                continue
            if isinstance(rb, str):
                try:
                    rb = json.loads(rb)
                except Exception:
                    continue
            msgs = rb.get("messages")
            if isinstance(msgs, list) and msgs:
                return msgs
    return None


async def wait_roundlist(db, conv, timeout_s):
    """轮询等该会话的 roundlist 行落库且 usermsg 已回填；返回最后一次读到的行。"""
    deadline = time.time() + timeout_s
    row = None
    while time.time() < deadline:
        con = sqlite3.connect(db)
        try:
            row = con.execute(
                "SELECT usermsg FROM roundlist WHERE conv_id=? ORDER BY round_id DESC LIMIT 1",
                (conv,)).fetchone()
        finally:
            con.close()
        if row and (row[0] or "").strip():
            return row
        await asyncio.sleep(1.0)
    return row


async def case_b_send(ev, db, conv):
    await ev(call("create_session", "", "", "303", CID_RND))     # 命中预置会话 → load 回历史
    await asyncio.sleep(3)
    await ev(call("chat_start", USER2, "", "304", CID_RND))
    # 🔴 轮询等本轮 roundlist 行落库，**不靠固定 sleep**：
    #   roundlist 行是 run 收口时才写的（ensure 插行 → updateLLM 回填 usermsg），
    #   固定 sleep(8) 在 LLM 响应稍慢时就读到「还没插行 / usermsg 还没回填」⇒ 随机红。
    await wait_roundlist(db, conv, 90)

    # B1（真正的回归点）：发给 LLM 的 messages 里，历史必须按 user1 → assistant1 → user2 排。
    #    ⚠ 新架构（src/agent/{core,llm,prompt} 整树删除后）把历史作为**独立 message** 发送，
    #    不再拼成旧架构那种「任务：user1 --- assistant1 --- user2」信封；
    #    所以回归点要守 **LLM 请求的 messages 顺序**，不是 roundlist.usermsg 的信封格式。
    msgs = llm_request_messages(CID_RND[:7])
    roles = [(m.get("role"), str(m.get("content", ""))[:40]) for m in msgs] if msgs else []

    def _idx(role, needle):
        for i, (r, c) in enumerate(roles):
            if r == role and needle in c:
                return i
        return -1

    i1, i2, i3 = _idx("user", USER1), _idx("assistant", ASST1), _idx("user", USER2)
    check("B1. 发给 LLM 的历史顺序正确（user1 → assistant1 → user2，未被 assistant 抢占）",
          i1 >= 0 and i2 > i1 and i3 > i2,
          "roles=%s" % roles[:6])

    # B2（当前契约）：roundlist.usermsg = **本轮送进模型的完整输入上下文**（不含 system）。
    #    ⇒ 历史 user/assistant + 本轮 user 都在里面；这正是「把 usermsg 补全」的目的。
    r = await wait_roundlist(db, conv, 30)
    um = (r[0] if r else "") or ""
    check("B2. roundlist.usermsg = 本轮送进模型的完整输入（历史 user/assistant + 本轮 user）",
          USER1 in um and ASST1 in um and USER2 in um, "usermsg=%r" % um[:60])


async def main():
    make_sandbox()
    proc, ws, ev = await launch()
    if not ev:
        check("A. 沙箱 app 启动 / CDP 就绪", False)
        return
    print("  CDP 就绪")
    await case_a(ev)
    b = case_b(ev)
    if b:
        db, pid = b
        conv = seed_history(db, pid)
        print(f"  预置既有会话 conversationId={CID_RND!r} convId={conv}（含一轮历史）")
        await case_b_send(ev, db, conv)
    await ws.close()
    proc.terminate()
    await asyncio.sleep(3)
    # 🔴 只 terminate 主程序不够：CEF 的 node.exe 子进程会活下来锁住沙箱里的文件
    #    ⇒ 下一轮 rmtree 删不掉 ⇒ copytree 撞「目录已存在」。一并杀干净。
    sandbox_lib.kill_sandbox_procs(SBX, CDP_PORT)


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except Exception as e:
        import traceback
        traceback.print_exc()
        FAILS.append(f"异常：{e}")
    print(f"\n== verify_runtime_delivery：PASS {2 - len(FAILS)} / FAIL {len(FAILS)} ==")
    sys.exit(0 if not FAILS else 1)
