# -*- coding: utf-8 -*-
"""真 LLM 端点探测：/models、/chat/completions 与服务端上下文上限。"""
import json

from sub_agent_e2e_lib import sys_out

from . import conf
from .conf import _auth_headers, _urlopen


def probe_llm(timeout=15):
    """探真 LLM 在不在（返回 model 名；不在则返回 None）。

    🔴 **不能只打 /models**：有的远端 provider 不开放 /models（会 404），
       但 /chat/completions 是好的 ⇒ 必须两条路都试，否则闸门会假跳过。
    🔴 远端要带 Authorization header（401 也算「端点在，只是 key 不对」⇒ 报出来）。
    """
    import urllib.error
    import urllib.request
    # ---- ① /models（本地 llama.cpp / 开放该端点的远端）----
    try:
        req = urllib.request.Request(conf.REAL_LLM_BASE.rstrip("/") + "/models",
                                     headers=_auth_headers())
        with _urlopen(req, timeout) as r:
            data = json.loads(r.read().decode("utf-8", "replace"))
        ids = [m.get("id") for m in (data.get("data") or []) if m.get("id")]
        if ids:
            # 🔴 返回**配置指定的**模型名，不取 /models 列表的第一个：
            #    MiMo 的 /models 第一个是 `mimo-v2.5-asr`（**语音**模型）
            #    ⇒ 拿它跑文本对话会直接失败。
            #    （本机 llama.cpp 只有一个模型 ⇒ 这个坑在本地跑不出来。）
            #    本函数的语义是「探端点可不可用」，模型选择由配置决定。
            return conf.REAL_LLM_MODEL
    except urllib.error.HTTPError as e:
        sys_out("  /models 返回 HTTP %d（改试 /chat/completions）" % e.code)
    except Exception as e:
        sys_out("  /models 探测失败: %s" % e)
    # ---- ② /chat/completions（不开放 /models 的 provider）----
    try:
        body = json.dumps({
            "model": conf.REAL_LLM_MODEL, "messages": [{"role": "user", "content": "hi"}],
            "max_tokens": 8, "stream": False,
        }).encode("utf-8")
        h = {"Content-Type": "application/json"}
        h.update(_auth_headers())
        req = urllib.request.Request(conf.REAL_LLM_BASE.rstrip("/") + "/chat/completions",
                                     data=body, headers=h)
        with _urlopen(req, timeout) as r:
            r.read()
        return conf.REAL_LLM_MODEL
    except urllib.error.HTTPError as e:
        sys_out("  /chat/completions 返回 HTTP %d: %s" %
                (e.code, e.read().decode("utf-8", "replace")[:200]))
    except Exception as e:
        sys_out("  真 LLM 探测失败: %s" % e)
    return None


def probe_ctx_limit(base_url, model):
    """探服务端**真实**的上下文上限（token）。

    🔴 为什么必须探：`models.context_window` 写错 ⇒ 上下文压缩的触发阈值算错
       ⇒ 该压的时候不压 ⇒ 请求直接撞服务端上限（"request (N tokens) exceeds
       the available context size (M tokens)"）⇒ 任务在最后几轮崩掉。
       本机 llama.cpp 的错误消息里**直接给了上限**，从里面解析最准。
    探不出来（没超限 / 报错格式变了）⇒ 返回 0 = 不覆盖，用调用方给的值。

    🔴 **先读服务端的 /slots**（llama.cpp 专有端点，直接报**每槽**容量）：
       用「发超长请求逼它报错」的办法探，ctx 大了反而探不到（2026-10-28 实测：
       服务端每槽 32768 时，20000 字的试探请求**没超限** ⇒ 回退成默认值 16384
       ⇒ 模型库的 context_window 填小 ⇒ 压缩过早触发 ⇒ 又慢又失真）。
       /slots 拿不到（非 llama.cpp 服务）⇒ 再回退到「递增试探」。

    🔴 **远端 provider 不做递增试探**（2026-10-28，MiMo）：
       「发 40 万字的请求逼它报错」在本地是白嫖，在远端是**真烧钱 + 真占配额**
       （还要承担中途被限流/超时的风险）。
       远端 ⇒ 只读 /slots（没有就返回 0 = 用调用方给的值 / 厂商文档值）。
    """
    import urllib.error
    import urllib.request
    # ---- ① 优先读 /slots（直接给每槽容量，最准）----
    root = base_url.rstrip("/")
    if root.endswith("/v1"):
        root = root[:-3]
    try:
        with _urlopen(urllib.request.Request(root + "/slots"), timeout=15) as r:
            slots = json.loads(r.read().decode("utf-8", "replace"))
        if isinstance(slots, list) and slots:
            n = int(slots[0].get("n_ctx") or 0)
            if n > 0:
                sys_out("  服务端 /slots 报告每槽容量 = %d token（槽数=%d）" %
                        (n, len(slots)))
                return n
    except Exception:
        pass
    # ---- ② 回退：发超长 prompt 逼服务端报上限（长度递增）----
    # 🔴 远端（base_url 非 127.0.0.1 / localhost）**不做**：那是拿真钱试错。
    host = root.split("//", 1)[-1].split("/")[0].split(":")[0]
    if host not in ("127.0.0.1", "localhost", "::1"):
        sys_out("  远端 provider（%s）⇒ 跳过超长请求探测，请用 MEMOC_TEST_LLM_CTX 指定" % host)
        return 0
    # 用中文重复词构造足够长的 prompt（中文 ≈ 1 字 1 token，比英文更接近真实占用）。
    url = base_url.rstrip("/") + "/chat/completions"
    for n_chars in (20000, 60000, 160000, 400000):
        body = json.dumps({
            "model": model,
            "messages": [{"role": "user", "content": "测试" * n_chars}],
            "max_tokens": 16, "temperature": 0.1, "stream": False,
        }).encode("utf-8")
        h = {"Content-Type": "application/json"}
        h.update(_auth_headers())
        req = urllib.request.Request(url, data=body, headers=h)
        try:
            with _urlopen(req, 180) as r:
                r.read()
            continue        # 没超限 ⇒ 加长再试
        except urllib.error.HTTPError as e:
            msg = e.read().decode("utf-8", "replace")
        except Exception:
            return 0
        import re
        m = re.search(r"available context size \(?(\d+) tokens", msg)
        if m:
            return int(m.group(1))
        m = re.search(r"exceeds the available context size.*?(\d+)", msg)
        if m:
            return int(m.group(1))
        return 0
    return 0
