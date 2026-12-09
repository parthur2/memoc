# -*- coding: utf-8 -*-
"""verify_llm_server_error.py —— 「服务端报错必须被识别」的产品契约闸门。

被测契约（不是子 Agent 调度本身，是**所有轮次**都依赖的底层行为）：

    服务端在**流式响应**里报错时，memoc 必须
      ① 把错误**认出来**（不是当成「模型什么都没干」）；
      ② 把服务端给的**错误文案**透出来（不是只说「LLM 出错了」）；
      ③ 把这一轮判成**失败**（不是判成成功）；
      ④ **不重试**同一个请求（服务端明确拒绝 ⇒ 重发必然同样失败）。

🔴 **为什么这条要单独一个闸门**：
   真实服务端在流式请求里报错时，**HTTP 状态码仍是 200**，错误写在 SSE 段里：
       data: {"error":{"code":500,"message":"Context size has been exceeded."}}
   （llama.cpp 的上下文超限、vLLM 的调度失败都是这个形态。）
   以前的实现只读 SSE 的 `choices` 字段 ⇒ 这段被整个忽略 ⇒
   那一轮 content / tool_calls / finish_reason **全空** ⇒
   **表现为「模型什么都没干」**，上层完全看不出是服务端拒绝了请求。
   真 LLM 闸门碰得到这个形态，但**不可控**（要靠服务端真的超限才能触发）；
   本闸门用 mock 精确注入 ⇒ 每次都跑、且能断言错误文案。

跑法：python test/scripts/verify_llm_server_error.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from mock_llm_lib import MockLlm  # noqa: E402
from sub_agent_e2e_lib import (  # noqa: E402
    Case, Checker, q, round_rows, warm_up_storage, sys_out,
)

# 服务端的真实错误文案（llama.cpp 的原文）。
CTX_OVERFLOW = "Context size has been exceeded."


def _run_one(c, label, mock_kwargs, expect_msg, expect_requests=None):
    """跑一次 CLI，断言服务端错误被识别。"""
    case = Case(prefix="memoc_llmerr_")
    try:
        mock = MockLlm(reply="", **mock_kwargs)
        mock.start()
        try:
            warm_up_storage(case, mock.port)
            from sub_agent_e2e_lib import run_cli
            res = run_cli(case.storage, case.proj, "随便说点什么，触发一次 LLM 调用。",
                          timeout=120)
        finally:
            mock.stop()

        out = res.stdout or ""
        c.check(res.returncode != 0,
                "%s 退出码非 0（失败不能报成功）" % label,
                "rc=%s" % res.returncode)
        c.check("##finish##fail" in out,
                "%s 收尾标记是 ##finish##fail（不是 ok）" % label,
                out[-300:])
        c.check("##finish##ok" not in out,
                "%s 没有把失败说成 ok" % label,
                out[-300:])
        c.check(expect_msg in out,
                "%s stdout 带服务端错误文案" % label,
                "期望包含 %r；实际 stdout 尾部=%r" % (expect_msg, out[-300:]))
        c.check("##error##" in out,
                "%s stdout 有 ##error## 行" % label,
                out[-300:])

        # 落库：失败轮必须带 error 文案（不能只在 stdout 好看）。
        pdb = case.project_db()
        rows = round_rows(pdb) if pdb else []
        failed = [r for r in rows if (r["error"] or "").strip()]
        c.check(bool(failed),
                "%s 落库里有失败轮（error 非空）" % label,
                "rounds=%d" % len(rows))
        c.check(any(expect_msg in (r["error"] or "") for r in failed),
                "%s 失败轮的 error 含服务端文案" % label,
                str([(r["round_no"], (r["error"] or "")[:120]) for r in failed]))
        # 服务端拒绝了 ⇒ 一轮正文都不该有（模型根本没吐字）。
        #    以前这条路径会把「零输出」当成「模型什么都没说」落库 ⇒ 用户以为模型摆烂。
        c.check(all(not (r["content"] or "").strip() for r in rows),
                "%s 没有任何轮次落库正文（模型确实没吐字）" % label,
                str([(r["round_no"], (r["content"] or "")[:60]) for r in rows]))
        if expect_requests is not None:
            c.check(len(mock.requests) == expect_requests,
                    "%s 请求条数 = %d（服务端明确拒绝不该重发）" % (label, expect_requests),
                    "实际发了 %d 条" % len(mock.requests))
        return out
    finally:
        case.cleanup()


def main():
    c = Checker()
    sys_out("== 场景 1：服务端在**流里**报错（HTTP 200 + SSE 错误段）==")
    # 真实形态：HTTP 仍是 200，错误写在 SSE 的第一段里。
    _run_one(c, "S1 流内错误段",
             {"stream_error": {"error": {"code": 500, "type": "server_error",
                                         "message": CTX_OVERFLOW}}},
             CTX_OVERFLOW)

    sys_out("== 场景 2：服务端返回 HTTP 5xx + **结构化 error**（明确拒绝 ⇒ 不重试）==")
    # 🔴 这条以前是坏的：HTTP 5xx 不带 kLlmServerErrorPrefix ⇒ 会**重发同一个请求**
    #    （真 LLM 下每次白等 30–80 秒）；更糟的是重试若拿到空回复，
    #    失败会被「未完成信号 ⇒ 已续轮」洗掉 ⇒ 最后报 ##finish##ok。
    _run_one(c, "S2 HTTP 500 + 结构化 error",
             {"fail_at": set(range(0, 200)), "fail_status": 500,
              "fail_body": '{"error":{"code":500,"message":"%s"}}' % CTX_OVERFLOW},
             CTX_OVERFLOW, expect_requests=1)

    sys_out("== 场景 3：服务端在**流里**报错 ⇒ 明确拒绝 ⇒ **不重试** ==")
    case = Case(prefix="memoc_llmerr_")
    try:
        mock = MockLlm(reply="",
                       stream_error={"error": {"code": 500, "message": CTX_OVERFLOW}})
        mock.start()
        try:
            warm_up_storage(case, mock.port)
            from sub_agent_e2e_lib import run_cli
            res = run_cli(case.storage, case.proj, "随便说点什么。", timeout=120)
        finally:
            mock.stop()
        n_req = len(mock.requests)
        # 🔴 服务端明确拒绝（流内错误）⇒ 重发必然同样失败 ⇒ 只该发 1 条请求。
        c.check(n_req == 1,
                "S3 流内错误段后没有重发同一个请求",
                "实际发了 %d 条请求" % n_req)
    finally:
        case.cleanup()

    sys_out("== 场景 4：纯文本 5xx（**无**结构化 error）⇒ 瞬时 ⇒ 允许重试 ==")
    # 反向对照：网关抖动这类错误**没有**结构化 error ⇒ 允许重试 1 次。
    #    有了这条才说明「按 body 里有没有结构化 error 区分」不是「一律不重试」。
    case = Case(prefix="memoc_llmerr_")
    try:
        mock = MockLlm(reply="",
                       fail_at=set(range(0, 200)), fail_status=502,
                       fail_body="Bad Gateway")
        mock.start()
        try:
            warm_up_storage(case, mock.port)
            from sub_agent_e2e_lib import run_cli
            res = run_cli(case.storage, case.proj, "随便说点什么。", timeout=120)
        finally:
            mock.stop()
        n_req = len(mock.requests)
        c.check(n_req >= 2,
                "S4 纯文本 502 被当成瞬时错误重试了",
                "实际发了 %d 条请求" % n_req)
    finally:
        case.cleanup()

    return c.report()


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
