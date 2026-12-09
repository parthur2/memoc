# -*- coding: utf-8 -*-
"""verify_new_tools_real_llm.py —— 新增能力的**真 LLM** 端到端闸门。

验的是**真模型**能不能自己走完这些链路（不写死调用顺序与参数）：
  ① file_read 能直接读 **Markdown 文档**与 **SVG**（回执带 type=markdown / type=svg）；
  ② file_delete 走**软删除**：文件被移进项目内回收站（memoc/tmp/remove/），
     原位消失、回收站里**保留原相对路径结构**、索引有记录、30 天保留；
  ③ file_move 能**移动 / 改名**（源消失、目标在、相对路径正确）；
  ④ web_search 的 **mode=request** 能带 method/headers/body 发自定义 HTTP 请求
     （打到本地 mock 服务，验「参数真的发出去了」+ 响应回到模型）。

跑法：python test/scripts/verify_new_tools_real_llm.py
前置：真 LLM 端点可达（凭据从 MemoChat 库读，见 llm_endpoint.py）；build/release/agent_cli.exe 已构建。
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import http.server
import json
import os
import shutil
import socket
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sub_agent_e2e_lib import EXE, Checker, round_rows, sys_out  # noqa: E402
import verify_sub_agent_real_llm as R  # noqa: E402

R._load_endpoint()

MD_BODY = "# 季度报告\n\n这是一份用于验证 Markdown 直读的文档。"
SVG_BODY = ('<svg xmlns="http://www.w3.org/2000/svg" width="120" height="60">'
            '<rect width="120" height="60" fill="#eee"/>'
            '<text x="10" y="30">SVG 文本</text></svg>')
OLD_NAME_BODY = "这份文件要被改名"
API_REPLY = {"ok": True, "items": [1, 2, 3]}

# 🔴 任务书只**点名能力**，不写死调用顺序与参数（那是假 LLM 测试的做法）。
#    但必须**明确禁止委派**：scheduler 角色默认会先派子 Agent（agent_invoke），
#    而子 Agent（worker）不会去动文件 ⇒ 那条链路测的就不是这些工具了。
TASK_PROMPT = (
    "请在当前项目目录里完成下面这件事，**自己动手做，不要派子 Agent**（不要用 agent_invoke）：\n"
    "1) 用 file_read 读 report.md（Markdown 文档）和 logo.svg（矢量图），把两份内容都读回来；\n"
    "2) 用 file_delete 工具把 obsolete.txt 删掉（它会被移进回收站，删完原位就看不到它了，这是正确做法）；\n"
    "3) 用 file_move 工具把 old_name.txt 改名成 new_name.txt；\n"
    "4) 用 web_search 工具的 mode=request 模式，对本地接口 %s/api/echo 发一个请求，"
    "method=POST、body 传 {\"hello\":\"world\"}，把响应内容带回来；\n"
    "5) 最后用一段话总结你读到/删除/改名/请求的结果，并在正文里用 <resultsummary>…</resultsummary> 包裹这段总结。\n"
)

state = {"echo_hits": 0, "echo_method": "", "echo_body": "", "echo_header": ""}


class EchoHandler(http.server.BaseHTTPRequestHandler):
    """本地 mock 接口：把收到的 method / body / 头回显成 JSON。"""

    def log_message(self, fmt, *args):
        pass

    def _reply(self):
        length = int(self.headers.get("Content-Length", 0) or 0)
        raw = self.rfile.read(length) if length else b""
        state["echo_hits"] += 1
        state["echo_method"] = self.command
        state["echo_body"] = raw.decode("utf-8", errors="replace")
        state["echo_header"] = self.headers.get("X-Probe", "") or ""
        body = json.dumps(API_REPLY, ensure_ascii=False).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self._reply()

    def do_POST(self):
        self._reply()


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def seed_web_config(reg, port):
    """把 web 工具配置写进 registry.db（放开本机 mock 接口）。"""
    import sqlite3
    conn = sqlite3.connect(reg)
    cur = conn.cursor()
    rows = [
        ("agent.tool.web", "enabled", "1"),
        ("agent.tool.web", "fetch_allow_private", "1"),
        ("agent.tool.web", "fetch_allow_hosts", "127.0.0.1"),
    ]
    for keypath, keyname, val in rows:
        cur.execute(
            "INSERT OR REPLACE INTO agent_config(keypath, \"desc\", keyname, val, createtime, lastupdate)"
            " VALUES (?,?,?,?,0,0)",
            (keypath, "e2e", keyname, val),
        )
    conn.commit()
    conn.close()


def make_case(port):
    """临时工作区 + 真 LLM 种进 registry + 造样本文件。"""
    base, proj, storage, reg = R.make_case(prefix="memoc_newtools_")
    seed_web_config(reg, port)
    with open(os.path.join(proj, "report.md"), "w", encoding="utf-8") as f:
        f.write(MD_BODY)
    with open(os.path.join(proj, "logo.svg"), "w", encoding="utf-8") as f:
        f.write(SVG_BODY)
    with open(os.path.join(proj, "obsolete.txt"), "w", encoding="utf-8") as f:
        f.write("待软删除\n")
    with open(os.path.join(proj, "old_name.txt"), "w", encoding="utf-8") as f:
        f.write(OLD_NAME_BODY)
    return base, proj, storage


def run_cli(storage, proj, content, timeout=900):
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage
    env["MEMOC_LOGS_ROOT"] = os.path.join(storage, "logs")
    return R.subprocess.run(
        [EXE, "--storage", storage, "--content", content],
        cwd=proj, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=timeout)


def all_tool_calls(pdb):
    """全部轮次里的工具调用明细（含名字与入参）。"""
    out = []
    for row in round_rows(pdb):
        try:
            for tc in json.loads(row["toolcalls"] or "[]"):
                out.append(tc)
        except ValueError:
            continue
    return out


def main():
    c = Checker()
    sys_out("== 探测真 LLM ==")
    probe = R.probe_llm()
    if not probe:
        sys_out("  真 LLM 不可用（%s）⇒ 跳过本闸门" % R.REAL_LLM_BASE)
        return 0
    sys_out("  真 LLM 可用: %s" % probe)
    if not os.environ.get("MEMOC_TEST_LLM_MODEL"):
        R.REAL_LLM_MODEL = probe

    port = free_port()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), EchoHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    api = "http://127.0.0.1:%d" % port

    base, proj, storage = make_case(port)
    try:
        sys_out("== 跑真 LLM ==")
        t0 = time.time()
        res = run_cli(storage, proj, TASK_PROMPT % api)
        sys_out("  耗时 %ds" % int(time.time() - t0))
        c.check(res.returncode == 0, "N1 CLI 正常退出",
                "rc=%s err=%s" % (res.returncode, (res.stderr or "")[:200]))

        pdb = os.path.join(storage, "1", "1", "project.db")
        if not os.path.exists(pdb):
            c.check(False, "N2 项目库存在", pdb)
            return c.report()
        c.check(True, "N2 项目库存在", pdb)

        calls = all_tool_calls(pdb)
        names = [tc.get("name", "") for tc in calls]
        c.check("file_read" in names, "N3 真 LLM 调用了 file_read", str(names[:20]))
        c.check("file_delete" in names, "N4 真 LLM 调用了 file_delete", str(names[:20]))
        c.check("file_move" in names, "N5 真 LLM 调用了 file_move", str(names[:20]))
        c.check("web_search" in names, "N6 真 LLM 调用了 web_search", str(names[:20]))

        # ---- file_read：md / svg 直读 ----
        read_out = [tc.get("output") or "" for tc in calls if tc.get("name") == "file_read"]
        joined = "\n".join(read_out)
        c.check("季度报告" in joined, "N7 file_read 读出了 Markdown 正文", joined[:160])
        c.check("<svg" in joined, "N8 file_read 读出了 SVG 源码", joined[:160])
        c.check("type=markdown" in joined or "type=svg" in joined,
                "N9 file_read 回执标出了文件类型", joined[:160])

        # ---- file_delete：软删除 ----
        c.check(not os.path.exists(os.path.join(proj, "obsolete.txt")),
                "N10 被软删除的文件原位已消失")
        trashed = os.path.join(proj, "memoc", "tmp", "remove", "obsolete.txt")
        c.check(os.path.exists(trashed), "N11 文件进了回收站且保留原相对路径", trashed)
        index = os.path.join(proj, "memoc", "tmp", "remove", "index.jsonl")
        c.check(os.path.exists(index), "N12 回收站里有索引文件", index)
        if os.path.exists(index):
            with open(index, "r", encoding="utf-8", errors="replace") as f:
                c.check("obsolete.txt" in f.read(), "N13 索引记下了被删文件", index)

        # ---- file_move：改名 ----
        c.check(os.path.exists(os.path.join(proj, "new_name.txt")),
                "N14 file_move 把文件改名成功")
        c.check(not os.path.exists(os.path.join(proj, "old_name.txt")),
                "N15 旧文件名已不存在")
        if os.path.exists(os.path.join(proj, "new_name.txt")):
            with open(os.path.join(proj, "new_name.txt"), "r", encoding="utf-8",
                      errors="replace") as f:
                c.check(f.read() == OLD_NAME_BODY, "N16 改名后内容没变")

        # ---- web_search mode=request ----
        web_calls = [tc for tc in calls if tc.get("name") == "web_search"]
        req_call = None
        for tc in web_calls:
            inp = tc.get("input") or {}
            if str(inp.get("mode", "")) == "request":
                req_call = tc
                break
        c.check(req_call is not None, "N17 真 LLM 用的是 mode=request",
                str([(tc.get("input") or {}) for tc in web_calls][:3]))
        if req_call is not None:
            inp = req_call.get("input") or {}
            c.check(str(inp.get("method", "")).upper() == "POST",
                    "N18 请求方法真的是 POST", str(inp))
            c.check(bool(inp.get("body")), "N19 请求体非空", str(inp))
        c.check(state["echo_hits"] >= 1, "N20 mock 接口真的收到了请求",
                "hits=%d" % state["echo_hits"])
        c.check(state["echo_method"] == "POST", "N21 服务端收到的是 POST",
                state["echo_method"])
        c.check("hello" in state["echo_body"], "N22 服务端收到了请求体", state["echo_body"][:120])
        web_out = "\n".join((tc.get("output") or "") for tc in web_calls)
        c.check("items" in web_out, "N23 响应内容回到 LLM", web_out[:200])

        return c.report()
    finally:
        server.shutdown()
        if os.environ.get("MEMOC_KEEP_CASE") == "1":
            sys_out("  保留临时目录: %s" % base)
        else:
            shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
