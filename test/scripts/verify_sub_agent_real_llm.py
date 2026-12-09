# -*- coding: utf-8 -*-
"""verify_sub_agent_real_llm.py —— 子 Agent 调度**真 LLM** 端到端闸门。

被测需求：`doc/product/official/agent/sub_agent_scheduler.md`。

🔴 **与假 LLM 闸门的区别**：
   假 LLM（verify_sub_agent_e2e.py）验的是「**我们的实现**对不对」——
   剧本是脚本写死的，工具调用形态由测试决定。
   本脚本验的是「**真模型**能不能用起来」——
   模型自己决定调哪个工具、传什么参数、什么时候收尾。
   错一个参数名、漏一个必填字段、数组参数不会序列化，模型就会自己走偏 ⇒ 这条路才测得出来。

链路：真 LLM（llama.cpp @ 127.0.0.1:8091，走 OpenAI 兼容接口）
      → 真 agent_cli.exe → 真工具执行（真起子 Agent 线程）
      → 真落库（project.db）→ 断言。

🔴 **为什么用真 LLM 时不能靠 mock 的协议编码**：真模型走的是 llama.cpp --jinja 的
   **原生 function-calling**（请求体带 `tools` 数组 ⇒ 服务端回 `delta.tool_calls`）。
   这条路的参数类型是保真的（数组还是数组），与 XML 正文协议不同 ⇒ 两条都要测。

实现拆分（本文件只做编排，逻辑在同目录 _subagent_parts/ 下，各文件均 < 30KB）：
  _subagent_parts/conf.py        真 LLM 端点配置与 HTTP 直连/代理口径
  _subagent_parts/probe.py       端点探测与服务端上下文上限探测
  _subagent_parts/case_setup.py  临时工作区 + registry.db 建库 + 种真 LLM + CLI 调用
  _subagent_parts/assertions.py  落库断言（R1~R22）

跑法：python test/scripts/verify_sub_agent_real_llm.py
前置：llama.cpp server 已在 http://127.0.0.1:8091 跑着（curl --noproxy '*' .../v1/models 能回）。
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from sub_agent_e2e_lib import Checker, sys_out  # noqa: E402

from _subagent_parts import conf  # noqa: E402
from _subagent_parts.assertions import (TASK_PROMPT, check_cli, check_conv_msgs,  # noqa: E402
                                        check_files, check_round_isolation,
                                        check_subagents, check_think, check_tool_usage,
                                        check_toolcalls, collect_main_calls, load_rounds)
from _subagent_parts.case_setup import find_project_db, make_case, run_cli  # noqa: E402
from _subagent_parts.probe import probe_llm  # noqa: E402


def main():
    c = Checker()
    sys_out("== 探测真 LLM ==")
    probe = probe_llm()
    if not probe:
        sys_out("  真 LLM 不可用（%s）⇒ 跳过本闸门" % conf.REAL_LLM_BASE)
        return 0
    sys_out("  真 LLM 可用: %s" % probe)
    # 🔴 **用配置指定的模型，不拿 /models 列表的第一个**：
    #    MiMo 的 /models 第一个是 `mimo-v2.5-asr`（**语音**模型）⇒ 拿它跑文本对话
    #    会被服务端拒。只在「没显式指定」时才回落到探测结果。
    if not os.environ.get("MEMOC_TEST_LLM_MODEL"):
        conf.REAL_LLM_MODEL = probe

    base, proj, storage, reg = make_case()
    try:
        # 🔴 任务书要**明确点名**每个工具要干什么（真模型不知道有这些工具）。
        #    但不能把「调用顺序」写死成脚本 —— 那就退化成假 LLM 测试了。
        #    这里的做法：点名**要用哪些能力**，让模型自己决定顺序与参数。
        sys_out("== 跑真 LLM（这一轮要几十秒～几分钟）==")
        t0 = time.time()
        res = run_cli(storage, proj, TASK_PROMPT)
        elapsed = int(time.time() - t0)
        sys_out("  跑完，耗时 %d 秒，rc=%s" % (elapsed, res.returncode))

        check_cli(c, res)

        pdb = find_project_db(storage)
        c.check(pdb is not None, "R3 项目库存在", str(storage))
        if not pdb:
            return c.report()

        # ---- 子 Agent 真被派出去过 ----
        sub = check_subagents(c, pdb)
        if not sub:
            return c.report()

        # ---- 子 Agent 真干了活（写了文件）----
        check_files(c, proj)

        # ---- 主会话调用了哪些调度工具 ----
        rounds = load_rounds(pdb)
        main_rounds, main_calls = collect_main_calls(rounds)
        names = [t.get("name") for t in main_calls]
        used = set(names)
        sys_out("  真 LLM 实际调用的工具: %s" % sorted(used))

        check_tool_usage(c, pdb, main_calls, used)

        # ---- 轮次隔离：子 Agent 的轮不混进主会话 ----
        check_round_isolation(c, rounds, sub, main_rounds)

        # ---- 会话与消息 ----
        check_conv_msgs(c, pdb)

        # ---- toolcalls 明细表（落库路由表是否真的在跑）----
        check_toolcalls(c, pdb)

        # ---- 回归锁：模型级思考控制必须下发到**每一轮**（含子 Agent）----
        check_think(c, pdb)
        return c.report()
    finally:
        # 🔴 MEMOC_KEEP_CASE=1 ⇒ 保留临时目录（取证用：LLM 请求体在日志里）。
        if os.environ.get("MEMOC_KEEP_CASE") == "1":
            sys_out("  保留临时目录: %s" % base)
        else:
            shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
