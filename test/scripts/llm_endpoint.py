# -*- coding: utf-8 -*-
"""llm_endpoint.py —— 真 LLM 闸门的**端点配置加载器**（单一入口）。

🔴 **为什么要有这个模块**（2026-10-28）：
   真 LLM 闸门要连的端点有三种形态，配置口径必须统一：
     ① 本机 llama.cpp：http://127.0.0.1:8091/v1，无鉴权，ctx 从 /slots 读
     ② 远端 provider（MiMo 等）：https://…/v1，**要 Bearer key**，ctx 靠配置
     ③ 中间代理 / 抓包端点：同上但走代理
   三条真 LLM 闸门（verify_sub_agent_real_llm / _resume_real_llm / _human_real_llm）
   都要这些信息 ⇒ 放一处，避免三份各写一遍、其中一份忘了带 key。

🔴 **key 的真源 = 用户自己的配置库**（MemoChat 的 memochat.db），
   **不进 git、不进日志、不进文档**。读取优先级：
     环境变量 MEMOC_TEST_LLM_KEY > MemoChat 库 > 空（本地端点无需 key）
"""
import os
import sqlite3
import sys

# 用户自己的 MemoChat 配置库（provider/model 真源）。
MEMOCHAT_DB = os.environ.get("MEMOC_TEST_LLM_DB", r"D:\tools\memo\.memo\memochat.db")

# 默认真 LLM 端点：本机 llama.cpp（保持历史行为不变）。
DEFAULT_BASE = "http://127.0.0.1:8091/v1"
DEFAULT_MODEL = "qwen27B"


def _read_memochat_provider(provider="mimo"):
    """从 MemoChat 的库里读 provider 的 base_url / api_key。"""
    if not os.path.exists(MEMOCHAT_DB):
        return None
    try:
        con = sqlite3.connect("file:%s?mode=ro" % MEMOCHAT_DB.replace("\\", "/"), uri=True)
        try:
            row = con.execute(
                "SELECT base_url, api_key FROM providers WHERE name=? AND status=1",
                (provider,)).fetchone()
        finally:
            con.close()
        if not row:
            return None
        return {"base_url": (row[0] or "").rstrip("/"), "api_key": row[1] or ""}
    except Exception:
        return None


def _read_memochat_model(model_id, provider="mimo"):
    """从 MemoChat 的库里读模型的 context_window / max_output。"""
    if not os.path.exists(MEMOCHAT_DB):
        return None
    try:
        con = sqlite3.connect("file:%s?mode=ro" % MEMOCHAT_DB.replace("\\", "/"), uri=True)
        try:
            row = con.execute(
                "SELECT m.context_window, m.max_output FROM models m"
                " JOIN providers p ON p.id = m.provider_id"
                " WHERE m.model_id=? AND p.name=?",
                (model_id, provider)).fetchone()
        finally:
            con.close()
        return {"context_window": row[0], "max_output": row[1]} if row else None
    except Exception:
        return None


def resolve(provider="mimo", model_id="mimo-v2.6-flash"):
    """解析本次要用的真 LLM 端点配置。

    返回 dict：{base, model, key, ctx, use_proxy, source}
    🔴 **环境变量优先级最高**：CI / 临时换端点时不必改代码。
    🔴 **MEMOC_TEST_LLM_PROVIDER** 可以切 provider（默认 mimo）。
    """
    provider = os.environ.get("MEMOC_TEST_LLM_PROVIDER", provider)
    cfg = {"source": "env", "use_proxy": False}

    base = os.environ.get("MEMOC_TEST_LLM_BASE", "").strip()
    model = os.environ.get("MEMOC_TEST_LLM_MODEL", "").strip()
    key = os.environ.get("MEMOC_TEST_LLM_KEY", "")
    ctx = int(os.environ.get("MEMOC_TEST_LLM_CTX", "0") or 0)

    # 端点与 key 没给全 ⇒ 从 MemoChat 库补（本地端点不需要 key）。
    if not base or not key:
        p = _read_memochat_provider(provider)
        if p:
            if not base:
                base = p["base_url"]
            if not key:
                key = p["api_key"]
            cfg["source"] = "memochat:" + provider

    if not base:
        base = DEFAULT_BASE
    if not model:
        model = model_id
    if not ctx:
        m = _read_memochat_model(model, provider)
        if m and m.get("context_window"):
            ctx = int(m["context_window"])

    cfg.update({
        "base": base.rstrip("/"),
        "model": model,
        "key": key,
        "ctx": ctx,
    })
    return cfg


def apply(module):
    """把解析出的配置写进闸门模块的模块级变量（闸门读这些变量）。

    🔴 之所以要「写回模块」而不是直接传参：闸门脚本里到处直接引用
       R.REAL_LLM_BASE 这类模块级常量（三个脚本都这么写）⇒ 改接口要动三处。
    """
    cfg = resolve()
    module.REAL_LLM_BASE = cfg["base"]
    module.REAL_LLM_MODEL = cfg["model"]
    module.REAL_LLM_KEY = cfg["key"]
    module.REAL_LLM_USE_PROXY = cfg["use_proxy"]
    if cfg["ctx"]:
        os.environ["MEMOC_TEST_LLM_CTX"] = str(cfg["ctx"])
    return cfg


def describe(cfg):
    """人可读的一行摘要（**不打印 key**）。"""
    return ("端点=%s 模型=%s key=%s ctx=%s 来源=%s" % (
        cfg["base"], cfg["model"],
        ("有(%d字符)" % len(cfg["key"])) if cfg["key"] else "无",
        cfg["ctx"] or "未指定", cfg["source"]))


if __name__ == "__main__":
    print(describe(resolve()))
