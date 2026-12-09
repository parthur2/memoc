# -*- coding: utf-8 -*-
"""sub_agent_e2e_lib.py —— 子 Agent 调度 E2E 的共享底座。

被测需求：`doc/product/official/agent/sub_agent_scheduler.md`（子 Agent 调度）。

🔴 三条铁律（与 sandbox_lib.py 同口径）：
  1. **不碰用户真实工作区** —— 一律跑在 tempfile.mkdtemp 的临时目录里（storage 与项目目录都在里面）。
  2. **只用真二进制** —— 跑的是 `build/release/agent_cli.exe`；工具是真执行、子 Agent 是真起线程、
     轮次与工具调用是真落库（project.db）。
  3. **断言只看落库结果 + 发给 LLM 的请求体** —— stdout 只是事件流，不作为判据。

🔴 工具调用有**三条协议路径**，本底座都能发，闸门必须三条都跑：
  - `native`：OpenAI 原生 tool_calls（SSE 的 delta.tool_calls）。llama.cpp --jinja / vLLM 等
    **原生 function-calling** 的服务端走这条 ⇒ 参数类型保真（数组还是数组）。
  - `xml`：正文协议 `<tool_call><function=X><parameter=k>v</parameter></function></tool_call>`。
    🔴 **参数值一律被当成字符串**（见 `src/agent/infra/llm/tool_text.cpp` 的 `xmlToolCall`）
    ⇒ 数组参数（如 `agent_spawn.tasks`）必须写成 JSON 文本，否则工具必失败。
  - `json`：正文协议的 JSON 形态 `{"name":"X","arguments":{...}}` ⇒ 参数类型保真。

角色识别（不靠端口、不靠顺序）：**请求体里有没有角色的提示词**
  - scheduler 的 system prompt 含「你是调度 Agent」
  - worker（子 Agent）的 system prompt 含「你是任务执行 Agent」
"""
import glob
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(errors="replace")
    except Exception:
        pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "release", "agent_cli.exe")

# 角色提示词里的特征串（与 src/.memoc/agent/{scheduler,worker}.yaml 一一对应）。
SCHEDULER_MARK = "你是调度 Agent"
WORKER_MARK = "你是任务执行 Agent"

# 子 Agent 状态（= subagentlist.runstatus，与 src/agent/product/subagent/sub_agent_types.h 同口径）。
ST_CREATED, ST_RUNNING, ST_DONE, ST_FAILED, ST_INTERRUPTED = 0, 1, 2, 3, 4


def sys_out(text):
    print(text)


# ---------------------------------------------------------------- 协议编码

def xml_tool_call(name, args):
    """把工具调用编成**正文协议(XML)**。

    🔴 XML 的参数值全是字符串 ⇒ 数组/对象参数必须先 dump 成 JSON 文本
    （后端 `parseArrayField` 会把字符串再解析回数组；不是所有模型都走原生 function-calling）。
    """
    parts = ["<tool_call><function=%s>" % name]
    for key, val in (args or {}).items():
        if isinstance(val, (dict, list)):
            val = json.dumps(val, ensure_ascii=False)
        parts.append("<parameter=%s>%s</parameter>" % (key, val))
    parts.append("</function></tool_call>")
    return "".join(parts)


def json_tool_call(name, args):
    """把工具调用编成**正文协议(JSON)**（参数类型保真）。"""
    return json.dumps({"name": name, "arguments": args or {}}, ensure_ascii=False)


def native_tool_call(name, args):
    """把工具调用编成**原生 OpenAI tool_calls**（MockLlm 的字典形态）。"""
    return {"tool_calls": [{"name": name, "arguments": args or {}}]}


def encode_tool_call(mode, name, args):
    """按协议模式编码一次工具调用（native 返回字典，xml/json 返回文本）。"""
    if mode == "native":
        return native_tool_call(name, args)
    if mode == "json":
        return json_tool_call(name, args)
    return xml_tool_call(name, args)


# ---------------------------------------------------------------- 假 LLM 路由

class RoleRouter:
    """按**请求内容**把请求分流到 scheduler / worker 两条剧本。

    为什么不按到达顺序：子 Agent 是**并行**跑的 ⇒ worker 请求的到达顺序不确定
    ⇒ 按序号发的剧本会在真并发下错位 ⇒ 必须靠请求内容分流。

    剧本项有两种形态：
      - 直接值（str / dict）：每次都回它。
      - **可调用对象** `fn(router, body) -> reply`：需要「运行期才知道的东西」时用
        （worker 的 agent_id 要等 CLI 同步完 agentlist 才知道；subid / conv_id 要查库才知道）。

    🔴 worker 剧本必须**按子 Agent 分开计数**（worker_key_fn）：多个子 Agent 是并行跑的，
    共用一个计数器 ⇒ 第二个子 Agent 的**第一轮**就拿到了剧本的第 2 项（= 最终总结）
    ⇒ 它的工具调用从没执行 ⇒ 测出来的是「少跑了一轮」而不是「跑错了」。
    """

    def __init__(self, scheduler_script, worker_script, registry_db=None, project_db=None,
                 worker_key_fn=None):
        # 剧本 = 列表，每项是 MockLlm 的 reply 形态（str / dict / callable）。
        self.scheduler_script = list(scheduler_script)
        self.worker_script = list(worker_script)
        # registry_db / project_db 可以是**路径**，也可以是**取路径的函数**——
        # 项目库是 CLI 跑起来之后才有的 ⇒ 必须惰性取（早取只会拿到 None）。
        self.registry_db = registry_db
        self.project_db = project_db
        # worker 剧本的分桶键（默认不分桶 ⇒ 全体子 Agent 共用一个计数器）。
        self.worker_key_fn = worker_key_fn
        self.scheduler_seen = 0
        self.worker_seen = 0
        self.worker_seen_by_key = {}
        self.scheduler_bodies = []
        self.worker_bodies = []

    @staticmethod
    def _resolve(x):
        return x() if callable(x) else x

    # ---- 运行期取真值 ----

    def worker_id(self):
        """worker 角色的 agent_id（CLI 启动时同步进 registry.db ⇒ 请求到达时一定有了）。"""
        path = self._resolve(self.registry_db)
        return worker_agent_id(path) if path else 0

    def conv_id(self):
        """当前会话的 conv_id（本用例只有一个会话 ⇒ 取最大的那个）。"""
        rows = q(self._resolve(self.project_db),
                 "SELECT conv_id FROM conversationlist ORDER BY conv_id DESC LIMIT 1")
        return int(rows[0]["conv_id"]) if rows else 0

    def subids(self):
        """已建行的子 Agent subid 列表（按 subid 升序）。"""
        return [int(r["subid"]) for r in subagent_rows(self._resolve(self.project_db))]

    def first_subid(self):
        ids = self.subids()
        return ids[0] if ids else 0

    def subid_csv(self):
        return ",".join(str(i) for i in self.subids())

    # ---- 分流 ----

    @staticmethod
    def classify(body):
        """返回 "scheduler" / "worker" / "other"。"""
        text = json.dumps(body, ensure_ascii=False)
        if WORKER_MARK in text:
            return "worker"
        if SCHEDULER_MARK in text:
            return "scheduler"
        return "other"

    def reply_fn(self, index, requests):
        body = requests[index] if index < len(requests) else {}
        role = self.classify(body)
        if role == "scheduler":
            self.scheduler_bodies.append(body)
            i = self.scheduler_seen
            self.scheduler_seen += 1
            script = self.scheduler_script
        elif role == "worker":
            self.worker_bodies.append(body)
            key = self.worker_key_fn(body) if self.worker_key_fn else "_"
            i = self.worker_seen_by_key.get(key, 0)
            self.worker_seen_by_key[key] = i + 1
            self.worker_seen += 1
            script = self.worker_script
        else:
            # 认不出来的请求（例如内部压缩请求）⇒ 回一段空正文，不参与剧本。
            return "（内部请求，忽略）"
        if not script:
            return ""
        item = script[min(i, len(script) - 1)]
        if callable(item):
            return item(self, body)
        return item


# ---------------------------------------------------------------- 临时工作区

class Case:
    """一个测试用例的工作区：storage 根 + 项目目录 + 项目库路径。"""

    def __init__(self, prefix="memoc_subagent_"):
        self.base = tempfile.mkdtemp(prefix=prefix)
        self.proj = os.path.join(self.base, "proj")
        self.storage = os.path.join(self.base, "storage")
        os.makedirs(self.proj)
        os.makedirs(self.storage)

    def project_db(self):
        hits = glob.glob(os.path.join(self.storage, "*", "*", "project.db"))
        return hits[0] if hits else None

    def registry_db(self):
        return os.path.join(self.storage, "registry.db")

    def cleanup(self):
        shutil.rmtree(self.base, ignore_errors=True)


def run_cli(storage, proj, content, timeout=300):
    """跑一次真 agent_cli.exe（跑 agent ⇒ 会真的调 LLM）。返回 CompletedProcess。"""
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage
    return subprocess.run(
        [EXE, "--storage", storage, "--content", content],
        cwd=proj, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=timeout)


def open_storage(storage, timeout=120):
    """只**开库建表**，不跑 agent（`--cfg-list` ⇒ 打印配置后退出）。

    🔴 为什么不能拿「跑一次 agent」当建表手段：registry.db 里还没有模型时，
    agent 会**回落到本机真 LLM**（settings.json 里的 8091）⇒ 真发一条请求 ⇒
    27B 模型生成上百 token 要几十秒～几分钟 ⇒ 看起来像「卡死」。
    实测：这一条让整轮闸门多花 1～2 分钟，而且真 LLM 的输出会污染断言。
    """
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage
    return subprocess.run(
        [EXE, "--storage", storage, "--cfg-list"],
        cwd=storage, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=timeout)


def warm_up_storage(case, port):
    """先建出 registry.db（不调 LLM），再种 mock 模型。"""
    open_storage(case.storage)
    if not os.path.exists(case.registry_db()):
        raise SystemExit("registry.db 没建出来: %s" % case.registry_db())
    seed_registry(case.registry_db(), port)
    # 建表那一跑留下的项目库是空会话 ⇒ 删掉（含 WAL 边车），让断言只看本次的真会话。
    purge_project_dbs(case.storage)


def purge_project_dbs(storage):
    """删项目库主文件 + WAL/SHM 边车（只删主文件 ⇒ WAL 会把旧行重放回来）。"""
    n = 0
    for db in glob.glob(os.path.join(storage, "*", "*", "project.db*")):
        try:
            os.remove(db)
            n += 1
        except OSError:
            pass
    return n


def seed_registry(reg_path, port, model="mock-model", context_window=131072):
    """把 mock provider / endpoint / model 种进 registry.db（默认模型）。"""
    con = sqlite3.connect(reg_path)
    try:
        cur = con.cursor()
        now = int(time.time() * 1000)
        cur.execute("UPDATE models SET is_default=0 WHERE is_default=1")
        cur.execute("DELETE FROM providers WHERE name=?", ("mock-sub",))
        cur.execute(
            "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
            " api_format, status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            ("mock-sub", "mock-sub", "", "openai", "http://127.0.0.1:%d/v1" % port, "mock-key",
             "chat_completions", 1, 999, "{}", now, now))
        pid = cur.lastrowid
        cur.execute(
            "INSERT INTO api_endpoints (provider_id, path, label, api_type, is_default, status, sort_order)"
            " VALUES (?,?,?,?,?,?,?)",
            (pid, "/chat/completions", "Chat Completions", "openai", 1, 1, 0))
        cur.execute(
            "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default, status,"
            " context_window, max_output, pricing, extra, sort_order, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            (pid, model, model, "text", 1, 1, context_window, 2048, "{}", "{}", 999, now, now))
        con.commit()
    finally:
        con.close()


def worker_agent_id(reg_path):
    """registry.db 里 worker 角色的 agent_id（子 Agent 必须用它；0 = 查不到）。"""
    if not os.path.exists(reg_path):
        return 0
    con = sqlite3.connect("file:%s?mode=ro" % reg_path, uri=True)
    try:
        row = con.execute("SELECT agent_id FROM agentlist WHERE agent_name='worker'").fetchone()
        return int(row[0]) if row else 0
    except sqlite3.Error:
        return 0
    finally:
        con.close()


# ---------------------------------------------------------------- 落库查询

def q(project_db, sql, args=()):
    """只读查 project.db。返回 list[dict]。

    🔴 **返回类型 = list[dict]** ⇒ 取标量要写 `rows[0]["列名"]` / `rows[0].get("列名")`，
       **不能**写 `rows[0][0]`（dict 用整数下标取值会抛 KeyError）。
       ⚠️ 同名不同义：`smoke_persist_4tables.py` 里**自己定义**的 `q()`
          返回的是 tuple 列表 ⇒ 那里 `[0][0]` 才对。两处别串。
       （2026-10-28 教训：human 闸门误用 `[0][0]` 且被 `except Exception` 静默吞掉
        ⇒ 增量起点恒为 0 ⇒ 假红 3 项。）
    """
    if not project_db or not os.path.exists(project_db):
        return []
    con = sqlite3.connect("file:%s?mode=ro" % project_db, uri=True)
    con.row_factory = sqlite3.Row
    try:
        return [dict(r) for r in con.execute(sql, args).fetchall()]
    except sqlite3.Error:
        return []
    finally:
        con.close()


def subagent_rows(project_db):
    return q(project_db, "SELECT subid, project_id, agent_id, conv_id, msg_id, title, message, result,"
                        " result_summary, runstatus, errormsg, file_changes, launch_kind, resumed_from"
                        " FROM subagentlist ORDER BY subid")


def round_rows(project_db):
    return q(project_db, "SELECT round_id, conv_id, subid, msg_id, round_no, rtype, content,"
                         " toolcalls, error FROM roundlist ORDER BY round_id")


def toolcall_rows(project_db):
    return q(project_db, "SELECT toolcall_id, conv_id, msg_id, roundid, subid, tool_name, input,"
                         " output, status FROM toolcalls ORDER BY toolcall_id")


def message_rows(project_db):
    return q(project_db, "SELECT msg_id, conv_id, message, result, result_summary FROM messagelist"
                         " ORDER BY msg_id")


def conversation_rows(project_db):
    return q(project_db, "SELECT conv_id, title, status FROM conversationlist ORDER BY conv_id")


# ---------------------------------------------------------------- 断言器

class Checker:
    """极简断言器：失败记下来，最后统一报（不抛异常 ⇒ 一次跑完所有断言）。"""

    def __init__(self):
        self.total = 0
        self.failed = 0
        self.failures = []

    def check(self, ok, name, detail=""):
        self.total += 1
        if ok:
            sys_out("  [PASS] %s" % name)
        else:
            self.failed += 1
            self.failures.append(name)
            sys_out("  [FAIL] %s  %s" % (name, detail))
        return bool(ok)

    def report(self):
        sys_out("== %d/%d PASS ==" % (self.total - self.failed, self.total))
        if self.failures:
            sys_out("失败项：")
            for f in self.failures:
                sys_out("  - %s" % f)
        return self.failed
