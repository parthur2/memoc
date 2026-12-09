# -*- coding: utf-8 -*-
"""verify_sub_agent_e2e.py —— 子 Agent 调度端到端闸门（假 LLM，**覆盖全部 10 个调度工具**）。

被测需求：`doc/product/official/agent/sub_agent_scheduler.md`（唯一产品文档）。

链路：假 LLM（真 HTTP + 真 SSE）→ 真 agent_cli.exe → 真工具执行（真起子 Agent 线程）
      → 真落库（project.db）→ 断言读路径隔离 + 10 个工具的返回都真的回喂给了模型。

🔴 为什么跑**三种协议**：
  - native（OpenAI 原生 tool_calls）：llama.cpp --jinja / vLLM 等原生 function-calling 的形态。
  - xml（正文协议 XML）：**prompt 默认教的就是这条**；它的参数值一律是字符串
    ⇒ 数组参数（agent_spawn.tasks）必须能还原，否则 agent_spawn 在这条路上完全不可用。
  - json（正文协议 JSON）：参数类型保真的另一种正文协议。
  三条路的参数形态不同 ⇒ 只测一条就会漏掉另外两条上的坑。

覆盖的 10 个工具：agent_invoke / agent_spawn / agent_wait / agent_resume(见 resume 脚本)
                 / agent_list / agent_result / agent_history
                 / conv_list / conv_messages / conv_roundlist

跑法：python test/scripts/verify_sub_agent_e2e.py
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import json
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sub_agent_e2e_lib import (  # noqa: E402
    ST_DONE, Case, Checker, RoleRouter, encode_tool_call, message_rows, q, round_rows,
    run_cli, subagent_rows, sys_out, warm_up_storage,
)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mock_llm_lib import MockLlm  # noqa: E402

# 任务书正文（子 Agent 能看到的唯一描述 ⇒ 也用来在 worker 侧认领自己的任务）。
TASK_A = "任务书A：把第一节写完"
TASK_B = "任务书B：把第二节写完"
TASK_C = "任务书C：串行补一段收尾"

# 子 Agent 的最终回答（必须带 <resultsummary> ⇒ 否则后端判「本轮未完成」⇒ 一路续轮到上限）。
def worker_final(body):
    tag = _task_tag(body)
    return "子 Agent 已完成 %s\n<resultsummary>完成 %s</resultsummary>" % (tag, tag)


def build_worker_script(mode):
    """worker 剧本：先写文件，再给最终总结（**每个子 Agent 各走一遍**）。

    🔴 剧本按「子 Agent 的任务书」分桶（worker_key_fn）——多个子 Agent 并行跑，
    共用一个计数器会让第二个子 Agent 第一轮就拿到「最终总结」⇒ 它的工具调用从没跑过。
    """
    def write_call(router, body):
        return encode_tool_call(mode, "file_write",
                                {"path": "out_%s.txt" % _task_tag(body),
                                 "content": "由 %s 写入\n" % _task_tag(body)})

    def final(router, body):
        return worker_final(body)

    return [write_call, final]


def worker_key(body):
    """子 Agent 的分桶键 = 它的任务书（不同子 Agent ⇒ 不同任务书）。"""
    return _task_tag(body)


def _task_tag(body):
    for m in (body.get("messages") or []):
        c = str(m.get("content") or "")
        for key in (TASK_A, TASK_B, TASK_C):
            if key in c:
                return key.split("：")[0]
    return "x"


def build_scheduler_script(mode):
    """scheduler 剧本：9 次工具调用 + 1 次收尾（每次只调一个工具 ⇒ 轮次与工具一一对应）。"""
    def tc(name, args_fn):
        return lambda router, body: encode_tool_call(mode, name, args_fn(router))

    return [
        # 1) 并行派两个子 Agent
        tc("agent_spawn", lambda r: {"tasks": [
            {"title": "写第一节", "message": TASK_A, "agent_id": r.worker_id()},
            {"title": "写第二节", "message": TASK_B, "agent_id": r.worker_id()}]}),
        # 2) 等它们跑完
        tc("agent_wait", lambda r: {"timeout_sec": 60}),
        # 3) 列本会话的子 Agent
        tc("agent_list", lambda r: {}),
        # 4) 取结果
        tc("agent_result", lambda r: {"subids": r.subid_csv()}),
        # 5) 看子 Agent 的轮次历史
        tc("agent_history", lambda r: {"subid": r.first_subid(), "stype": 0}),
        # 6) 列会话
        tc("conv_list", lambda r: {}),
        # 7) 取会话消息
        tc("conv_messages", lambda r: {"conv_id": r.conv_id()}),
        # 8) 取轮次列表
        tc("conv_roundlist", lambda r: {}),
        # 9) 串行再派一个（agent_invoke）
        tc("agent_invoke", lambda r: {"title": "串行补一段", "message": TASK_C,
                                      "agent_id": r.worker_id()}),
        # 10) 收尾总结
        lambda r, b: "两个子 Agent 与一个串行子 Agent 都已完成。\n"
                     "<resultsummary>已派 3 个子 Agent 并全部完成</resultsummary>",
    ]


# 每个工具在**下一次请求**里必须能看到它的返回（否则 = 工具没真跑 / 返回没回喂）。
#
# 🔴 断言要**按工具名定位到那一条 tool_result**，不能在整个请求体里全文找 marker 字符串：
#    不同工具的返回里会有同名子串（例如 agent_history 的输出里也含 "rounds"、
#    agent_list 的输出里也含 "conversations"）⇒ 全文找会**假阳性通过**，
#    真正没跑的工具反而被别的工具的返回顶掉了。
EXPECTED_MARKERS = [
    ("agent_spawn", '"subids"'),
    ("agent_wait", '"status":"done"'),
    ("agent_list", '"agents"'),
    ("agent_result", '"result_summary"'),
    ("agent_history", '"round_count"'),
    ("conv_list", '"conversations"'),
    ("conv_messages", '"messages"'),
    ("conv_roundlist", '"rounds"'),
    ("agent_invoke", '"status":"done"'),
]


def tool_results_in(body):
    """从请求体里抽出所有 tool_result 信封：返回 [(tool_name, 信封全文), ...]。

    信封形态（见 src/agent/infra/llm/tool_envelope.h 的 buildXmlEnvelope）：
        <tool_result round="6" seq="1/2" tool="agent_list" status="ok" …>…</tool_result>
    """
    out = []
    for m in (body.get("messages") or []):
        content = str(m.get("content") or "")
        idx = 0
        while True:
            start = content.find("<tool_result ", idx)
            if start < 0:
                break
            end = content.find("</tool_result>", start)
            if end < 0:
                break
            block = content[start:end]
            name = ""
            p = block.find('tool="')
            if p >= 0:
                q_ = block.find('"', p + 6)
                if q_ > 0:
                    name = block[p + 6:q_]
            out.append((name, block))
            idx = end + 1
    return out


def run_case(mode):
    """跑一轮完整用例（一个协议模式）。返回 (res, router, case)。"""
    case = Case(prefix="memoc_subagent_%s_" % mode)
    mock = MockLlm(reply="", model="mock-model")
    mock.start()
    try:
        warm_up_storage(case, mock.port)
        router = RoleRouter(build_scheduler_script(mode), build_worker_script(mode),
                            registry_db=case.registry_db, project_db=case.project_db,
                            worker_key_fn=worker_key)
        mock.reply_fn = router.reply_fn
        res = run_cli(case.storage, case.proj, "请派子 Agent 完成三段内容")
        return res, router, case
    finally:
        mock.stop()


def check_case(c, mode, res, router, case):
    label = "[%s]" % mode
    pdb = case.project_db()

    # ---- A. 角色分流正确 ----
    c.check(len(router.scheduler_bodies) >= len(EXPECTED_MARKERS) + 1,
            "%s A1 scheduler 请求数够（每个工具一次 + 收尾）" % label,
            "n=%d" % len(router.scheduler_bodies))
    c.check(len(router.worker_bodies) >= 3,
            "%s A2 worker 请求数够（3 个子 Agent 各至少一轮）" % label,
            "n=%d" % len(router.worker_bodies))
    c.check(res.returncode == 0, "%s A3 CLI 正常退出" % label, "rc=%s err=%s" %
            (res.returncode, (res.stderr or "")[-300:]))

    # ---- B. 10 个工具的返回真的回喂给了模型 ----
    for i, (name, marker) in enumerate(EXPECTED_MARKERS):
        idx = i + 1  # 第 i+1 次 scheduler 请求里带着第 i 次工具调用的返回
        body = router.scheduler_bodies[idx] if idx < len(router.scheduler_bodies) else {}
        # 🔴 按工具名精确定位到**那一条** tool_result 信封，再在信封里找 marker。
        blocks = [b for (n, b) in tool_results_in(body) if n == name]
        c.check(len(blocks) == 1,
                "%s B %s 的返回回喂给了模型（有一条 tool_result）" % (label, name),
                "请求#%d 该工具的信封数=%d（全部工具=%s）"
                % (idx, len(blocks), [n for (n, _) in tool_results_in(body)]))
        if not blocks:
            continue
        blk = blocks[0]
        c.check('status="ok"' in blk,
                "%s B %s 的返回状态是 ok" % (label, name), blk[:200])
        c.check(marker in blk,
                "%s B %s 的返回内容含 %s" % (label, name, marker), blk[:300])

    # ---- C. 落库：子 Agent 行 ----
    subs = subagent_rows(pdb)
    c.check(len(subs) == 3, "%s C1 subagentlist 有 3 行（2 并行 + 1 串行）" % label,
            "n=%d" % len(subs))
    c.check(all(int(s["runstatus"]) == ST_DONE for s in subs),
            "%s C2 三个子 Agent 都是 done" % label,
            str([(s["subid"], s["runstatus"], s["errormsg"]) for s in subs]))
    conv_ids = set(int(s["conv_id"]) for s in subs)
    parent_conv = router.conv_id()
    c.check(len(conv_ids) == 1 and parent_conv in conv_ids,
            "%s C3 子 Agent 复用父会话 conv_id（不新建会话）" % label,
            "subs=%s parent=%s" % (sorted(conv_ids), parent_conv))
    wid = router.worker_id()
    c.check(all(int(s["agent_id"]) == wid for s in subs),
            "%s C4 子 Agent 挂在 worker 角色上" % label,
            str([(s["subid"], s["agent_id"]) for s in subs]) + " wid=%s" % wid)
    c.check(any("第一节" in (s["message"] or "") for s in subs) and
            any("第二节" in (s["message"] or "") for s in subs),
            "%s C5 任务书落库（子 Agent 看到的唯一描述）" % label)

    # ---- D. 落库：轮次隔离 ----
    rounds = round_rows(pdb)
    child_rounds = [r for r in rounds if int(r["subid"]) > 0]
    main_rounds = [r for r in rounds if int(r["subid"]) == 0]
    c.check(len(child_rounds) >= 3, "%s D1 有子 Agent 的轮次行（subid>0）" % label,
            "n=%d" % len(child_rounds))
    c.check(all(int(r["msg_id"]) == 0 for r in child_rounds),
            "%s D2 子 Agent 轮次行 msg_id=0（不挂父会话的消息）" % label,
            str([(r["round_id"], r["msg_id"]) for r in child_rounds]))
    c.check(all(int(r["conv_id"]) == parent_conv for r in child_rounds),
            "%s D3 子 Agent 轮次行的 conv_id = 父会话 conv_id" % label,
            str(sorted(set(int(r["conv_id"]) for r in child_rounds))))
    c.check(all(int(r["msg_id"]) > 0 for r in main_rounds),
            "%s D4 主会话轮次行 msg_id>0（不是子 Agent 的）" % label,
            str([(r["round_id"], r["msg_id"]) for r in main_rounds]))
    c.check(len(main_rounds) >= len(EXPECTED_MARKERS) + 1,
            "%s D5 主会话轮次数 = 工具调用数 + 收尾" % label, "n=%d" % len(main_rounds))

    # ---- E. 落库：轮次里的工具调用 ----
    # 🔴 CLI 路径把工具调用写在 **roundlist.toolcalls**（JSON）；独立的 toolcalls **表**
    #    是**桌面路径**（事件 sink）的产物，CLI/TUI 不写它 ⇒ 这里断言 roundlist.toolcalls。
    main_calls, child_calls = [], []
    for r in rounds:
        try:
            arr = json.loads(r["toolcalls"] or "[]")
        except ValueError:
            arr = []
        (child_calls if int(r["subid"]) > 0 else main_calls).extend(arr)
    c.check(len(child_calls) >= 3, "%s E1 子 Agent 的工具调用落库（roundlist.toolcalls）" % label,
            "n=%d" % len(child_calls))
    c.check(any(t.get("name") == "file_write" for t in child_calls),
            "%s E2 子 Agent 真调用了 file_write" % label,
            str(sorted(set(t.get("name") for t in child_calls))))
    main_names = sorted(set(t.get("name") for t in main_calls))
    c.check("agent_spawn" in main_names and "agent_invoke" in main_names,
            "%s E3 主会话的调度工具调用真落库" % label, str(main_names))
    c.check(all(t.get("ok") for t in main_calls),
            "%s E4 主会话的调度工具调用全部成功" % label,
            str([(t.get("name"), t.get("error")) for t in main_calls if not t.get("ok")]))
    c.check(all(int(r["subid"]) == 0 for r in rounds
                if any(t.get("name", "").startswith("agent_") for t in json.loads(r["toolcalls"] or "[]"))),
            "%s E5 调度工具只出现在主会话轮次（subid=0）里" % label)

    # ---- F. 落库：会话与消息隔离 ----
    msgs = message_rows(pdb)
    c.check(all(int(m["msg_id"]) > 0 for m in msgs),
            "%s F1 messagelist 没有 msg_id=0 的行（子 Agent 不写主会话消息）" % label,
            str([(m["msg_id"]) for m in msgs]))
    c.check(len(msgs) >= 2, "%s F2 主会话消息落库（用户 1 条 + 助手若干）" % label,
            "n=%d" % len(msgs))
    convs = q(pdb, "SELECT conv_id FROM conversationlist")
    c.check(len(convs) == 1, "%s F3 只有 1 个会话（子 Agent 不新建会话）" % label,
            "n=%d" % len(convs))

    # ---- G. 子 Agent 真的干了活 ----
    # 🔴 查「任务书」而不是「第一节」：子 Agent 的**最终回答**是 worker 自己写的
    #    （"子 Agent 已完成 任务书A"）⇒ 它含的是**任务书标记**，不是任务书正文里的「第一节」。
    c.check(any("任务书" in (s["result"] or "") for s in subs),
            "%s G1 子 Agent 的结果落库（result 含任务书标记）" % label,
            str([(s["subid"], (s["result"] or "")[:40]) for s in subs]))
    c.check(all("任务书" in (s["result"] or "") for s in subs),
            "%s G1b 每个子 Agent 的结果都含它自己的任务书标记" % label,
            str([(s["subid"], (s["result"] or "")[:40]) for s in subs]))
    c.check(any(s["result_summary"] for s in subs),
            "%s G2 子 Agent 的 result_summary 落库" % label)
    files = sorted(f for f in os.listdir(case.proj) if f.startswith("out_"))
    c.check(len(files) >= 3, "%s G3 子 Agent 写的文件真落盘" % label, str(files))
    c.check(any(s["file_changes"] and s["file_changes"] not in ("[]", "") for s in subs),
            "%s G4 子 Agent 的 file_changes 落库" % label,
            str([(s["subid"], (s["file_changes"] or "")[:40]) for s in subs]))

    # ---- H. 读路径隔离（主会话读到的轮次里没有子 Agent 的）----
    main_only = q(pdb, "SELECT COUNT(*) AS n FROM roundlist WHERE subid=0 AND rtype=0")[0]["n"]
    c.check(int(main_only) == len(main_rounds),
            "%s H1 主会话轮次计数只算 subid=0" % label,
            "sql=%s rows=%d" % (main_only, len(main_rounds)))
    return c


def main():
    c = Checker()
    for mode in ("native", "xml", "json"):
        sys_out("---- 协议模式：%s ----" % mode)
        res, router, case = run_case(mode)
        try:
            check_case(c, mode, res, router, case)
        finally:
            case.cleanup()
    return c.report()


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
