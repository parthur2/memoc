# -*- coding: utf-8 -*-
"""真 LLM 端点配置与 HTTP 直连/代理口径。

🔴 **与 memoc 的 socket 传输层同口径**：memoc 的 HTTP 层是**自研 socket**（无 CONNECT
   代理能力）⇒ 探测必须默认直连，否则「探测能通、实跑不通」。
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from sub_agent_e2e_lib import sys_out  # noqa: E402

# 真 LLM 端点。
# 🔴 可用环境变量覆盖：闸门要能指向别的端点（如经透明代理抓包、或另一套模型服务）。
#
# 🔴 **远端 provider（需要鉴权 + 走 HTTPS）也支持**（2026-10-28：切到 MiMo）：
#   MEMOC_TEST_LLM_BASE   端点（含 /v1）
#   MEMOC_TEST_LLM_MODEL  模型名
#   MEMOC_TEST_LLM_KEY    API key（远端必填；本地留空）
#   MEMOC_TEST_LLM_CTX    服务端上下文上限（不给则自动探测）
#   MEMOC_TEST_LLM_PROXY  "1" = 探测走代理（默认**直连**，与 memoc 的
#                         自研 socket 传输层口径一致 —— 它**不支持代理**）
REAL_LLM_BASE = os.environ.get("MEMOC_TEST_LLM_BASE", "http://127.0.0.1:8091/v1")
REAL_LLM_MODEL = os.environ.get("MEMOC_TEST_LLM_MODEL", "qwen27B")
REAL_LLM_KEY = os.environ.get("MEMOC_TEST_LLM_KEY", "")
# 🔴 远端（默认）= MiMo（凭据从用户自己的 MemoChat 配置库读，见 llm_endpoint.py）；
#    本地（llama.cpp）= 显式设 MEMOC_TEST_LLM_BASE=http://127.0.0.1:8091/v1。
# 🔴 远端默认直连：memoc 的 HTTP 层是**自研 socket**（无 CONNECT 代理能力），
#    所以探测必须跟它同口径，否则「探测能通、实跑不通」。
REAL_LLM_USE_PROXY = os.environ.get("MEMOC_TEST_LLM_PROXY", "0") not in ("0", "", "false")


def _load_endpoint():
    """把端点配置（base/model/key/ctx）落到本模块的全局变量上。"""
    try:
        import llm_endpoint
    except ImportError:
        return
    cfg = llm_endpoint.resolve()
    global REAL_LLM_BASE, REAL_LLM_MODEL, REAL_LLM_KEY
    REAL_LLM_BASE = cfg["base"]
    REAL_LLM_MODEL = cfg["model"]
    REAL_LLM_KEY = cfg["key"]
    # ⚠️ 沿用原脚本写法：REAL_LLM_USE_PROXY **不进 global**（局部赋值）——
    #    保持与拆分前**完全一致**的行为（模块级值仍由环境变量决定）。
    REAL_LLM_USE_PROXY = cfg["use_proxy"]
    if cfg["ctx"]:
        os.environ["MEMOC_TEST_LLM_CTX"] = str(cfg["ctx"])
    sys_out("  " + llm_endpoint.describe(cfg))


_load_endpoint()


def _urlopen(req, timeout):
    """按 REAL_LLM_USE_PROXY 决定走代理还是直连（口径与 memoc 的 socket 层一致）。"""
    import urllib.request
    if REAL_LLM_USE_PROXY:
        return urllib.request.urlopen(req, timeout=timeout)
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    return opener.open(req, timeout=timeout)


def _auth_headers():
    return {"Authorization": "Bearer " + REAL_LLM_KEY} if REAL_LLM_KEY else {}
