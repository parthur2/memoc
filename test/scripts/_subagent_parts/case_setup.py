# -*- coding: utf-8 -*-
"""临时工作区 + registry.db 建库 + 种真 LLM + CLI 调用封装。"""
import glob
import os
import sqlite3
import subprocess
import time

from sub_agent_e2e_lib import EXE, sys_out

from . import conf
from .probe import probe_ctx_limit

# 真模型跑一轮要几十秒 ⇒ 超时给足。
RUN_TIMEOUT = 900

# 10 个新增内置工具（需求 §5.2～§5.11）。
REQUIRED_TOOLS = [
    "agent_invoke", "agent_spawn", "agent_wait",
    "agent_list", "agent_result", "agent_history",
    "conv_list", "conv_messages", "conv_roundlist",
]


def seed_real_registry(reg_path, base_url, model, ctx_window=0, api_key=None):
    """把真 LLM 的 provider / endpoint / model 种进 registry.db（并设为默认）。

    🔴 api_key 必传（远端 provider）；本地 llama.cpp 传空串即可。
    """
    con = sqlite3.connect(reg_path)
    try:
        cur = con.cursor()
        now = int(time.time() * 1000)
        cur.execute("UPDATE models SET is_default=0 WHERE is_default=1")
        cur.execute("DELETE FROM providers WHERE name=?", ("real-llm",))
        cur.execute(
            "INSERT INTO providers (name, display_name, icon, api_type, base_url, api_key,"
            " api_format, status, sort_order, extra, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            ("real-llm", "real-llm", "", "openai", base_url,
             conf.REAL_LLM_KEY if api_key is None else api_key,
             "chat_completions", 1, 998, "{}", now, now))
        pid = cur.lastrowid
        cur.execute(
            "INSERT INTO api_endpoints (provider_id, path, label, api_type, is_default, status, sort_order)"
            " VALUES (?,?,?,?,?,?,?)",
            (pid, "/chat/completions", "Chat Completions", "openai", 1, 1, 0))
        cur.execute(
            "INSERT INTO models (provider_id, model_id, display_name, model_type, is_default, status,"
            " context_window, max_output, pricing, extra, sort_order, created_at, updated_at)"
            " VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)",
            # 🔴 max_output 必须给足：Qwen3 这类 **reasoning 模型**会先烧一大段
            #    reasoning_content（实测思考 78 秒）⇒ max_output 给小了（4096）
            #    思考就把预算吃光 ⇒ 正文与 tool_calls **全被截断** ⇒ 表现为
            #    「模型什么都没干」���content 空 / toolcalls 空）。
            # 🔴 chat_template_kwargs = 关掉思考：llama.cpp 的 Qwen3 模板里
            #    `reasoning_effort|default('xhigh')` ⇒ **默认最高强度思考**，
            #    一次请求能烧几千 token 的 reasoning_content ⇒ 把请求顶爆服务端
            #    上下文（"Context size has been exceeded."）⇒ 同样表现为「什么都没干」。
            #    真 LLM 闸门要测的是「工具链能不能跑通」，不是「模型思考多久」。
            #    真源 = models.extra（不新增 DB 列）。
            # 🔴 context_window 必须写**服务端真实容量**：写大了 ⇒ 上下文压缩的触发
            #    阈值算错 ⇒ 该压不压 ⇒ 最后几轮直接撞服务端上限（实测第 5 轮
            #    "request (16979 tokens) exceeds the available context size (16384 tokens)"）。
            (pid, model, model, "text", 1, 1, ctx_window or 16384,
             # 🔴 max_output 跟 ctx 走：远端 ctx 大（MiMo 131072）时固定 4096 太小，
             #    模型长输出会被截断 ⇒ 同样表现为「工具调用被截断」。
             #    但也不能无脑给大 —— 输出 token 是**真金白银**（远端按 token 计费）。
             #    取 min(8192, max(4096, ctx/4))：够写工具参数与总结，又不爆预算。
             min(8192, max(4096, (ctx_window or 16384) // 4)), "{}",
             '{"chat_template_kwargs":{"enable_thinking":false}}', 998, now, now))
        con.commit()
    finally:
        con.close()


def load_mimo_config(provider="mimo"):
    """从 **MemoChat 的真实配置库**读 MiMo provider 的 base_url / api_key。

    🔴 **为什么从 MemoChat 读、而不是把 key 写进脚本**：
       1) key 是**用户资产**（token-plan 套餐）⇒ 不能进 git、进日志、进文档；
       2) MemoChat 的库（D:\\tools\\memo\\.memo\\memochat.db）是用户**已在用**的配置
          ⇒ 跟用户实际在用的端点一致，不会出现「测试用一套、生产用另一套」；
       3) key 会轮换 ⇒ 读库比硬编码更耐久。
       本机没有这份配置时 → 返回 None（调用方回落到环境变量）。
    """
    default_db = r"D:\tools\memo\.memo\memochat.db"
    db = os.environ.get("MEMOC_TEST_LLM_DB", default_db)
    if not os.path.exists(db):
        return None
    try:
        con = sqlite3.connect("file:%s?mode=ro" % db.replace("\\", "/"), uri=True)
        cur = con.cursor()
        row = cur.execute(
            "SELECT base_url, api_key FROM providers WHERE name=? AND status=1",
            (provider,)).fetchone()
        if not row:
            return None
        return {"base_url": (row[0] or "").rstrip("/"), "api_key": row[1] or ""}
    except Exception as e:
        sys_out("  读 MemoChat 配置失败(%s): %s" % (db, e))
        return None
    finally:
        try:
            con.close()
        except Exception:
            pass


def make_case(prefix="memoc_real_"):
    """临时工作区（隔离 storage 根）+ 建库 + 种真 LLM。"""
    import tempfile
    base = tempfile.mkdtemp(prefix=prefix)
    proj = os.path.join(base, "proj")
    storage = os.path.join(base, "storage")
    os.makedirs(proj)
    os.makedirs(storage)
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage
    # 🔴 只开库建表，不跑 agent（`--cfg-list` 打印配置后退出）——
    #    跑 agent 会**回落本机真 LLM**（那时还没种模型）⇒ 真发一条 27B 请求 ⇒ 极慢。
    subprocess.run([EXE, "--storage", storage, "--cfg-list"], cwd=storage, env=env,
                   capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
    reg = os.path.join(storage, "registry.db")
    if not os.path.exists(reg):
        raise SystemExit("registry.db 没建出来: %s" % reg)
    # 探服务端真实 ctx（探不到就用环境变量 / 默认值）。
    ctx_window = int(os.environ.get("MEMOC_TEST_LLM_CTX", "0") or 0)
    if not ctx_window:
        ctx_window = probe_ctx_limit(conf.REAL_LLM_BASE, conf.REAL_LLM_MODEL)
    sys_out("  服务端上下文上限 = %s token" % (ctx_window or "未知（沿用默认 16384）"))
    seed_real_registry(reg, conf.REAL_LLM_BASE, conf.REAL_LLM_MODEL, ctx_window)
    # 🔴 工具结果回喂上限（agent.tool.result.max_output_kb，单位 KB）：
    #    子 Agent 的结果整份回喂进主会话历史 ⇒ 2 个子 Agent 就 40KB ≈ 13K token
    #    ⇒ 在 16384 ctx 的服务端上必爆。截断机制本来就有（文档 L13），
    #    但默认 0 = 不限 ⇒ 这里显式设一个闸门能跑通的量。
    #    注意：这**只影响回喂给模型的量**，落库的 result/result_summary 不受影响。
    # 🔴 远端 ctx 大（MiMo 131072）时不用截那么狠 ⇒ 按 ctx 比例给。
    max_kb = int(os.environ.get("MEMOC_TEST_RESULT_KB", "0") or 0)
    if not max_kb:
        max_kb = 4 if (ctx_window or 16384) <= 32768 else 64
    subprocess.run([EXE, "--storage", storage, "--cfg-set",
                    "agent.tool.result", "max_output_kb", str(max_kb)],
                   cwd=storage, env=env, capture_output=True, text=True,
                   encoding="utf-8", errors="replace", timeout=120)
    return base, proj, storage, reg


def find_project_db(storage):
    hits = glob.glob(os.path.join(storage, "*", "*", "project.db"))
    return hits[0] if hits else None


def run_cli(storage, proj, content, timeout=RUN_TIMEOUT):
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage
    # 🔴 日志也隔离到临时目录（否则会污染 build/release/logs，且事后查不到本次的 trace）。
    env["MEMOC_LOGS_ROOT"] = os.path.join(storage, "logs")
    return subprocess.run(
        [EXE, "--storage", storage, "--content", content],
        cwd=proj, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=timeout)
