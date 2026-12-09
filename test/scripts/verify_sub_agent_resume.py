# -*- coding: utf-8 -*-
"""verify_sub_agent_resume.py —— 子 Agent「失败/中断 → 重开」闸门（假 LLM）。

被测需求：`doc/product/official/agent/sub_agent_scheduler.md` §八「子 Agent 的重开（resume）」。

🔴 **新语义（2026-11-03 起）**：`agent_resume` 不是「复活原 subid」，而是**另起一个新的子 Agent**：
   - 准入四条：当前这条消息之内 + 用 agent_spawn 并行派生 + 失败/中断 + 没被重开过；
   - 旧的子 Agent 行**一个字不动**（runstatus 仍是 interrupted）⇒ 历史不被搅在一起；
   - 新行 `resumed_from` = 旧 subid ⇒ 「已被重开过」可判 ⇒ 不能无限重开；
   - 重开出来的那个**不能再被重开**（链深度上限 `agent.subagent.resume_max_depth`，默认 1）。

链路：假 LLM（真 HTTP + 真 SSE）→ 真 agent_cli.exe → 真工具执行 → 真落库 → 断言。

🔴 **怎么制造「中断」**：
   `agent_spawn` 的 `timeout_sec` 会启动 `CancelWatchdog`（src/agent/product/subagent/
   sub_agent_runner.cpp）⇒ 到点后 `SubAgentRegistry::requestCancel(subid)`
   ⇒ 子 Agent 的 Core 在轮检查点退出 ⇒ `runstatus=4 (interrupted)`、`errormsg="父会话中断"`。

   🔴 **要造出「中断」而不是「轮数耗尽/正常完成」，worker 必须一直慢**：
   mock 默认秒回 ⇒ 子 Agent 会在看门狗到点前就跑完所有轮 ⇒ 测到的是 done 不是 interrupted。
   所以这里用 `MockLlm.delay_fn` 给 worker 的请求加 3 秒延迟（**只在第一阶段**），
   让看门狗（timeout_sec=2）必然先到。

🔴 **重开阶段必须快**：重开出来的子 Agent 要能正常收尾（给 `<resultsummary>`）⇒ 靠请求体里
   有没有「续跑指令」区分两阶段（续跑指令被拼进了**新子 Agent 的任务书**）。

跑法：python test/scripts/verify_sub_agent_resume.py
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sub_agent_e2e_lib import (  # noqa: E402
    ST_INTERRUPTED, Case, Checker, encode_tool_call, q, round_rows,
    run_cli, subagent_rows, sys_out, warm_up_storage, worker_agent_id,
)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mock_llm_lib import MockLlm  # noqa: E402

TASK = "任务书R：写一份需要恢复的文档"
RESUME_INSTRUCTION = "继续把文档写完"
RESUME_TAG = "恢复续跑标记"

# 看门狗超时（秒）与 worker 慢速（秒）—— 慢速必须大于超时，否则子 Agent 会先跑完。
WATCHDOG_SEC = 2
WORKER_SLOW_SEC = 3.0


def _task_tag(body):
    for m in (body.get("messages") or []):
        if TASK in str(m.get("content") or ""):
            return "R"
    return "x"


def _is_resume_request(body):
    """重开阶段的请求：体里有续跑指令（它被拼进了新子 Agent 的任务书）。"""
    for m in (body.get("messages") or []):
        if RESUME_INSTRUCTION in str(m.get("content") or ""):
            return True
    return False


def _tool_blocks(body, tool_name):
    """从请求体里抽出指定工具的 tool_result 信封全文列表。"""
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
            if 'tool="%s"' % tool_name in block:
                out.append(block)
            idx = end + 1
    return out


def build_scheduler_script(mode):
    """scheduler 剧本：spawn(带 2 秒超时) → wait → list(interrupted) → resume → 再次 resume → 收尾。"""
    def tc(name, args_fn):
        return lambda router, body: encode_tool_call(mode, name, args_fn(router))

    return [
        # 1) 派一个子 Agent，timeout_sec=2 ⇒ 2 秒后看门狗打断它
        tc("agent_spawn", lambda r: {"tasks": [
            {"title": "写需要恢复的文档", "message": TASK, "agent_id": r.worker_id()}],
            "timeout_sec": WATCHDOG_SEC}),
        # 2) 等它结束（它会因看门狗超时变成 interrupted）
        tc("agent_wait", lambda r: {"timeout_sec": 60}),
        # 3) 列出被中断的子 Agent
        tc("agent_list", lambda r: {"status": "interrupted"}),
        # 4) 重开它（这次 worker 能正常收尾）—— 显式给旧的 subid
        tc("agent_resume", lambda r: {"subids": r.old_subid(),
                                      "instruction": RESUME_INSTRUCTION}),
        # 5) 再重开一次同一个旧的 subid ⇒ 必须被拒（已被重开过）
        tc("agent_resume", lambda r: {"subids": r.old_subid()}),
        # 6) 收尾总结
        lambda r, b: "子 Agent 已被中断并重开成功。\n"
                     "<resultsummary>重开完成</resultsummary>",
    ]


class ResumeRouter:
    """按请求内容分流 scheduler / worker，并让两阶段的 worker 行为不同。"""

    def __init__(self, mode):
        self.mode = mode
        self.scheduler_script = build_scheduler_script(mode)
        self.scheduler_seen = 0
        self.scheduler_bodies = []
        self.worker_bodies = []
        self.worker_seen = 0
        self.worker_seen_by_key = {}
        self.subid = 0

    # ---- 运行期取真值 ----
    def worker_id(self):
        # 🔴 registry_db / project_db 是**方法**（库在 CLI 跑起来之后才有 ⇒ 必须惰性取）。
        return worker_agent_id(self.registry_db())

    def conv_id(self):
        rows = q(self.project_db(), "SELECT conv_id FROM conversationlist ORDER BY conv_id DESC LIMIT 1")
        return int(rows[0]["conv_id"]) if rows else 0

    def subids(self):
        return [int(r["subid"]) for r in subagent_rows(self.project_db())]

    def old_subid(self):
        """最早那一个子 Agent = 原始派生的那个（重开后它仍是第一行）。"""
        ids = self.subids()
        return str(ids[0]) if ids else "0"

    def reply_fn(self, index, requests):
        body = requests[index] if index < len(requests) else {}
        text = json.dumps(body, ensure_ascii=False)
        if "你是任务执行 Agent" in text:
            return self._worker_reply(body)
        if "你是调度 Agent" in text:
            return self._scheduler_reply(body)
        return "（内部请求，忽略）"

    def _scheduler_reply(self, body):
        self.scheduler_bodies.append(body)
        i = self.scheduler_seen
        self.scheduler_seen += 1
        script = self.scheduler_script
        item = script[min(i, len(script) - 1)]
        if callable(item):
            return item(self, body)
        return item

    def _worker_reply(self, body):
        self.worker_bodies.append(body)
        key = _task_tag(body)
        i = self.worker_seen_by_key.get(key, 0)
        self.worker_seen_by_key[key] = i + 1
        self.worker_seen += 1
        if _is_resume_request(body):
            # 重开阶段：正常收尾（带 <resultsummary>）。
            return ("子 Agent 已重开并完成 %s\n<resultsummary>%s 完成</resultsummary>"
                    % (RESUME_TAG, RESUME_TAG))
        # 第一阶段：一直要工具调用 ⇒ 永不收尾 ⇒ 只能被看门狗打断。
        return encode_tool_call(self.mode, "file_write",
                                {"path": "out_resume_loop.txt", "content": "还在跑\n"})


def run_case(mode):
    case = Case(prefix="memoc_resume_%s_" % mode)
    mock = MockLlm(reply="", model="mock-model")
    mock.start()
    try:
        warm_up_storage(case, mock.port)
        router = ResumeRouter(mode)
        router.registry_db = case.registry_db
        router.project_db = case.project_db
        mock.reply_fn = router.reply_fn
        # 🔴 只给**第一阶段**的 worker 请求加延迟（重开阶段必须快，否则重开也超时）。
        def delay_fn(index, requests):
            body = requests[index] if index < len(requests) else {}
            text = json.dumps(body, ensure_ascii=False)
            if "你是任务执行 Agent" in text and RESUME_INSTRUCTION not in text:
                return WORKER_SLOW_SEC
            return 0.0
        mock.delay_fn = delay_fn
        res = run_cli(case.storage, case.proj, "请派子 Agent 写文档，中断后重开")
        return res, router, case
    finally:
        mock.stop()


def check_case(c, mode, res, router, case):
    label = "[%s]" % mode
    pdb = case.project_db()
    bodies = router.scheduler_bodies

    # ---- A. 角色分流 / 退出码 ----
    c.check(len(bodies) >= 6,
            "%s A1 scheduler 请求数够（spawn/wait/list/resume/resume/收尾）" % label,
            "n=%d" % len(bodies))
    c.check(len(router.worker_bodies) >= 2,
            "%s A2 worker 请求数够（第一阶段 + 重开阶段）" % label,
            "n=%d" % len(router.worker_bodies))
    c.check(res.returncode == 0, "%s A3 CLI 正常退出" % label,
            "rc=%s err=%s" % (res.returncode, (res.stderr or "")[-300:]))

    # ---- B. 子 Agent 行：重开**另起一行**，旧行一个字不动 ----
    subs = subagent_rows(pdb)
    c.check(len(subs) == 2, "%s B1 subagentlist 有 2 行（原始 + 重开出来的）" % label,
            "n=%d" % len(subs))
    if len(subs) != 2:
        return c
    old, new = subs[0], subs[1]
    c.check(int(old["subid"]) > 0 and int(new["subid"]) > int(old["subid"]),
            "%s B2 重开出来的是**新** subid（不复用旧的）" % label,
            "old=%s new=%s" % (old["subid"], new["subid"]))
    c.check(int(old["runstatus"]) == ST_INTERRUPTED,
            "%s B3 旧子 Agent 仍是 interrupted（重开不动旧行）" % label,
            "runstatus=%s" % old["runstatus"])
    c.check(RESUME_TAG not in (old["result"] or ""),
            "%s B4 旧子 Agent 的 result 里没有重开阶段的产出" % label,
            str((old["result"] or "")[:80]))
    c.check(int(old["resumed_from"]) == 0,
            "%s B5 旧子 Agent 的 resumed_from=0（它不是重开出来的）" % label,
            str(old["resumed_from"]))
    c.check(int(new["resumed_from"]) == int(old["subid"]),
            "%s B6 新行 resumed_from = 旧 subid（血缘记在**新行**上）" % label,
            "resumed_from=%s old=%s" % (new["resumed_from"], old["subid"]))
    c.check(int(new["launch_kind"]) == 2,
            "%s B7 新行 launch_kind=2（并行派生）" % label, str(new["launch_kind"]))
    c.check(int(old["launch_kind"]) == 2,
            "%s B8 旧行 launch_kind=2（agent_spawn 派生的 ⇒ 可被重开）" % label,
            str(old["launch_kind"]))

    # ---- C. 新子 Agent 的任务书 = 原任务书 + 失败上下文 + 续跑要求 ----
    new_msg = new["message"] or ""
    c.check(TASK.split("：")[0] in new_msg,
            "%s C1 新任务书含原任务书" % label, str(new_msg[:120]))
    c.check(RESUME_INSTRUCTION in new_msg,
            "%s C2 新任务书含本轮续跑要求" % label, str(new_msg[:200]))
    c.check("上一轮尝试失败" in new_msg,
            "%s C3 新任务书带失败上下文（失败原因喂给新 Agent）" % label, str(new_msg[:200]))

    # ---- D. 新子 Agent 跑完了 ----
    c.check(int(new["runstatus"]) == 2,
            "%s D1 重开出来的子 Agent 跑完（done）" % label,
            "runstatus=%s err=%s" % (new["runstatus"], new["errormsg"]))
    c.check(RESUME_TAG in (new["result"] or ""),
            "%s D2 新行的 result 是重开阶段产出的" % label, str((new["result"] or "")[:80]))
    c.check(RESUME_TAG in (new["result_summary"] or ""),
            "%s D3 新行的 result_summary 是重开阶段产出的" % label,
            str((new["result_summary"] or "")[:80]))

    # ---- E. 轮次：旧轮没被动，新子 Agent 有自己的新轮 ----
    rounds = round_rows(pdb)
    old_rounds = [r for r in rounds if int(r["subid"]) == int(old["subid"])]
    new_rounds = [r for r in rounds if int(r["subid"]) == int(new["subid"])]
    c.check(len(old_rounds) >= 1, "%s E1 旧子 Agent 的轮次还在" % label, "n=%d" % len(old_rounds))
    c.check(len(new_rounds) >= 1, "%s E2 重开出来的子 Agent 有自己的轮次" % label,
            "n=%d" % len(new_rounds))
    new_nos = [int(r["round_no"]) for r in new_rounds]
    c.check(bool(new_nos) and new_nos[0] == 1,
            "%s E3 新子 Agent 的轮号从 1 开始（新会话，不接旧轮）" % label, str(new_nos))

    # ---- F. agent_resume 的返回：subids=新的、resumed_from=旧的 ----
    resume_blocks = []
    for b in bodies:
        resume_blocks.extend(_tool_blocks(b, "agent_resume"))
    c.check(len(resume_blocks) >= 2,
            "%s F1 agent_resume 的返回回喂给了模型（两次）" % label, "n=%d" % len(resume_blocks))
    if resume_blocks:
        blk = resume_blocks[0]
        c.check('status="ok"' in blk, "%s F2 agent_resume 返回状态 ok" % label, blk[:200])
        c.check('"subids":[%s]' % new["subid"] in blk,
                "%s F3 顶层 subids 里放的是**新起的** subid" % label, blk[:400])
        c.check('"resumed_from":[%s]' % old["subid"] in blk,
                "%s F4 resumed_from 里放的是被重开的旧 subid" % label, blk[:400])
        c.check('"status":"done"' in blk,
                "%s F5 agent_resume 报出新子 Agent 是 done" % label, blk[:400])
    # 🔴 工具结果块在**历史**里会重复出现（第 2 次调用的请求体里带着第 1 次的结果）
    #    ⇒ 不能按块下标取「第二次」⇒ 在全部块里找**被拒**的那次。
    rejected_blocks = [b for b in resume_blocks if '"status":"rejected"' in b]
    c.check(bool(rejected_blocks),
            "%s F6 第二次重开同一个子 Agent 被拒（不能无限重开）" % label,
            "块数=%d" % len(resume_blocks))
    if rejected_blocks:
        c.check("重开过" in rejected_blocks[0],
                "%s F7 被拒原因写明「已被重开过」" % label, rejected_blocks[0][:400])

    # ---- G. agent_wait 的返回：中断时它报的是 interrupted ----
    wait_blocks = []
    for b in bodies:
        wait_blocks.extend(_tool_blocks(b, "agent_wait"))
    c.check(len(wait_blocks) >= 1,
            "%s G1 agent_wait 的返回回喂给了模型" % label, "n=%d" % len(wait_blocks))
    if wait_blocks:
        blk = wait_blocks[0]
        c.check('status="ok"' in blk, "%s G2 agent_wait 返回状态 ok" % label, blk[:200])
        c.check('"status":"interrupted"' in blk,
                "%s G3 agent_wait 报出子 Agent 是 interrupted（真被打断过）" % label, blk[:400])

    # ---- H. agent_list(status=interrupted) 真的找得到，且清单项带重开标记 ----
    list_blocks = []
    for b in bodies:
        list_blocks.extend(_tool_blocks(b, "agent_list"))
    c.check(len(list_blocks) >= 1,
            "%s H1 agent_list 的返回回喂给了模型" % label, "n=%d" % len(list_blocks))
    if list_blocks:
        c.check('"status":"interrupted"' in list_blocks[0],
                "%s H2 agent_list 查到了 interrupted 的子 Agent" % label,
                list_blocks[0][:400])
        c.check('"launch_kind"' in list_blocks[0],
                "%s H3 清单项带 launch_kind（派生方式）" % label, list_blocks[0][:400])
        c.check('"resumable"' in list_blocks[0],
                "%s H4 清单项带 resumable（现在能不能重开）" % label, list_blocks[0][:400])

    # ---- I. 主会话只算自己的轮次 ----
    main_rounds = [r for r in rounds if int(r["subid"]) == 0]
    c.check(len(main_rounds) >= 6,
            "%s I1 主会话轮次数 >= 6（5 次工具调用 + 收尾）" % label, "n=%d" % len(main_rounds))
    msgs = q(pdb, "SELECT msg_id, conv_id FROM messagelist")
    c.check(all(int(m["msg_id"]) > 0 for m in msgs),
            "%s I2 messagelist 没有 msg_id=0 的行" % label, str(msgs))
    convs = q(pdb, "SELECT conv_id FROM conversationlist")
    c.check(len(convs) == 1, "%s I3 只有 1 个会话（重开不新建会话）" % label, str(convs))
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
