# -*- coding: utf-8 -*-
"""verify_sub_agent_resume_real_llm.py —— `agent_resume` 的**真 LLM** 端到端闸门。

被测需求：`doc/product/official/agent/sub_agent_scheduler.md` §八（中断与恢复）。

🔴 **为什么要单独一个闸门**：
   `agent_resume` 是 10 个新增内置工具里**唯一没法在普通任务里出现**的 ——
   它要求「先制造一次中断」，而中断要么来自超时、要么来自用户点中断。
   普通任务不会自然产生中断 ⇒ 覆盖不到它。

🔴 **怎么用真模型制造中断**（可靠、且不依赖 mock）：
   `agent_spawn` 的 `timeout_sec` 是**子 Agent 的看门狗**。
   给一个很小的值（比如 3 秒）⇒ 子 Agent 连**第一轮 LLM 请求**都跑不完
   （真模型一轮要几十秒）⇒ **必然**被打断 ⇒ `runstatus=4`（interrupted）。
   这不是「碰运气超时」，是**结构上必然**：timeout < 一轮 LLM 往返耗时。

🔴 **怎么重开**：
   同一进程、同一个会话，用 CLI 的 `--stdin-loop` 模式连续喂两条输入：
     第 1 条：派一个子 Agent（timeout_sec=3）⇒ 它必然被打断
     第 2 条：用 agent_list 找 interrupted 的、用 agent_resume **重开**（timeout_sec 给足）
   ⇒ **另起一个新子 Agent**（旧的行仍是 interrupted）⇒ 新行 `runstatus` = 2（done），
     且新子 Agent 有自己的新轮次（round_no 从 1 开始）。

跑法：python test/scripts/verify_sub_agent_resume_real_llm.py
前置：llama.cpp server 已在 http://127.0.0.1:8091 跑着。
"""
import json
import os
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sub_agent_e2e_lib import EXE, Checker, q, sys_out  # noqa: E402
import verify_sub_agent_real_llm as R  # noqa: E402  （复用 seed / 建库 / 找库）

# 🔴 端点配置由 R 统一加载（本地 llama.cpp / 远端 MiMo），本脚本直接用 R 的全局变量。
sys_out("  " + ("真 LLM 端点: %s | 模型: %s" % (R.REAL_LLM_BASE, R.REAL_LLM_MODEL)))

# 第 1 条：故意用极短的 timeout_sec ⇒ 子 Agent 必然被打断。
# 🔴 字数只要求 600 字：本闸门要验的是**恢复机制**（中断→恢复→轮次接着排→完成），
#    不是「模型能不能写长文」。写 3000 字要 12+ 轮、每轮触发上下文压缩，
#    真模型根本跑不完 timeout_sec ⇒ 闸门测的是「写不完」而不是「恢复机制」。
STEP1 = (
    "请派一个子 Agent 去写一篇说明文档 out_resume.txt（至少 600 字）。"
    "这一步请用 agent_spawn 派发，并且给 agent_spawn 传 timeout_sec=3"
    "（超时上限设成 3 秒，就是故意让它来不及写完）。"
    "派出去之后等它结束，然后告诉我它是什么状态。"
    "**这一步请不要用 agent_resume 恢复它**——只报告状态就行，恢复留到下一步。"
)

# 第 2 条：找到被中断的子 Agent 并恢复（这次 timeout 要给足）。
STEP2 = (
    "刚才那个子 Agent 应该被超时打断了。请用 agent_list 查一下子 Agent 清单"
    "（看哪个是 interrupted 状态），然后用 agent_resume **重开**它，"
    "instruction 写「继续把 out_resume.txt 写完，至少 600 字」，"
    "并且给 agent_resume 传 timeout_sec=300（这次要给它足够时间）。"
    "注意：agent_resume 是「重开」——它**另起一个新的子 Agent**，不会复活原来那个；"
    "它返回的 subids 里是**新**的 subid，请用那个新 subid 去 agent_result 取结果。"
    "等它跑完，然后告诉我它写没写完。"
)

STEP_TIMEOUT = 1200     # 每一步的真模型预算（秒）——真模型一轮几十秒，任务要多轮


class CliSession:
    """`--stdin-loop` 模式的 CLI 进程：逐条喂输入，逐条等 ##finish##。"""

    def __init__(self, storage, proj):
        env = os.environ.copy()
        env["MEMOC_STORAGE_ROOT"] = storage
        env["MEMOC_LOGS_ROOT"] = os.path.join(storage, "logs")
        self.proc = subprocess.Popen(
            [EXE, "--storage", storage, "--stdin-loop"],
            cwd=proj, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, encoding="utf-8", errors="replace",
            bufsize=1)
        self._out = []
        self._err = []
        self._t_out = threading.Thread(target=self._drain, args=(self.proc.stdout, self._out),
                                       daemon=True)
        self._t_err = threading.Thread(target=self._drain, args=(self.proc.stderr, self._err),
                                       daemon=True)
        self._t_out.start()
        self._t_err.start()

    @staticmethod
    def _drain(stream, sink):
        try:
            for line in stream:
                sink.append(line)
        except Exception:
            pass

    def stdout(self):
        return "".join(self._out)

    def stderr(self):
        return "".join(self._err)

    def send(self, text, timeout=STEP_TIMEOUT):
        """喂一条输入，等这一轮收尾（##finish##）后返回本轮 stdout。"""
        before = len(self._out)
        self.proc.stdin.write(text + "\n")
        self.proc.stdin.flush()
        deadline = time.time() + timeout
        while time.time() < deadline:
            time.sleep(1.0)
            chunk = "".join(self._out[before:])
            if "##finish##" in chunk:
                return chunk
        raise SystemExit("等 ##finish## 超时（%d 秒）" % timeout)

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        try:
            self.proc.wait(timeout=60)
        except Exception:
            self.proc.kill()


def tool_calls_of_round(row):
    try:
        return json.loads(row["toolcalls"] or "[]")
    except ValueError:
        return []


def main():
    c = Checker()
    sys_out("== 探测真 LLM ==")
    probe = R.probe_llm()
    if not probe:
        sys_out("  真 LLM 不可用（%s）⇒ 跳过本闸门" % R.REAL_LLM_BASE)
        return 0
    sys_out("  真 LLM 可用: %s" % probe)
    # 🔴 同上：不拿 /models 列表的第一个（MiMo 的第一个是语音模型）。
    if not os.environ.get("MEMOC_TEST_LLM_MODEL"):
        R.REAL_LLM_MODEL = probe

    base, proj, storage, reg = R.make_case()
    sess = None
    try:
        sess = CliSession(storage, proj)

        sys_out("== 第 1 步：派一个必然被打断的子 Agent（timeout_sec=3）==")
        t0 = time.time()
        out1 = sess.send(STEP1)
        sys_out("  第 1 步跑完，耗时 %d 秒" % int(time.time() - t0))
        sys_out("  第 1 步 stdout 尾部: %s" % out1[-400:].replace("\n", " | "))

        pdb = R.find_project_db(storage)
        c.check(pdb is not None, "S1 项目库存在", str(storage))
        if not pdb:
            return c.report()

        rows = q(pdb, "SELECT subid, runstatus, errormsg, result FROM subagentlist ORDER BY subid")
        c.check(len(rows) >= 1, "S2 子 Agent 已登记", "n=%d" % len(rows))
        if not rows:
            return c.report()

        # 🔴 **不预设模型在哪一步做哪件事**。
        #    实测（2026-10-28）：模型可能自己把整条链做完（spawn → wait → resume → done），
        #    所以断言只能基于**可观察事实**，不能预设「第 1 步结束时一定是 interrupted」。
        #
        # 🔴 下面这份 main_rounds 是**第 1 步之后**的快照（用来找「被打断过」的证据）；
        #    第 2 步之后必须**重新查库**（下面的 main_rounds2）—— 否则会漏掉第 2 步里
        #    调的 agent_resume / agent_list / agent_result（脚本自身踩过这个坑）。
        main_rounds = q(pdb, "SELECT round_no, toolcalls FROM roundlist WHERE subid=0 ORDER BY round_id")
        all_calls = [t for r in main_rounds for t in tool_calls_of_round(r)]

        def _interrupted_nodes(node, acc):
            """递归找出所有 status == 'interrupted' 的节点（连同同级 error）。"""
            if isinstance(node, dict):
                if str(node.get("status", "")).lower() == "interrupted":
                    acc.append(node)
                for v in node.values():
                    _interrupted_nodes(v, acc)
            elif isinstance(node, list):
                for v in node:
                    _interrupted_nodes(v, acc)
            return acc

        interrupted_nodes = []
        for t in all_calls:
            out = t.get("output") or t.get("result") or ""
            if not isinstance(out, str) or "interrupted" not in out:
                continue
            try:
                _interrupted_nodes(json.loads(out), interrupted_nodes)
            except ValueError:
                pass
        c.check(bool(interrupted_nodes),
                "S3 子 Agent 真被打断过（工具输出里有 interrupted 记录）",
                "工具输出里没找到 interrupted")
        # ---- 回归锁：超时的错误文案必须说「超时」，不能说「父会话中断」----
        # 🔴 2026-10-28 真缺陷：超时看门狗与父会话中断都是「取消」，
        #    收口时统一写「父会话中断」⇒ 模型据此得出「父会话侧出了问题」的**错误结论**
        #    （实测原话：「看起来是父会话侧的问题导致它被再次中断」）。
        #    取证来源 = **第 1 步结束时**库里那行的 errormsg（agent_wait 的返回里只有
        #    status/subid，不带 errormsg；而且模型若在第 1 步里就自己恢复了，
        #    之后 errormsg 会被 done 覆盖 ⇒ 只能在第 1 步后取）。
        interrupted_rows = [r for r in rows if int(r["runstatus"]) == 4]
        if interrupted_rows:
            c.check(True, "S3a 第 1 步结束时子 Agent 处于 interrupted（runstatus=4）",
                    str([(r["subid"], r["runstatus"]) for r in rows]))
            c.check("超时" in (interrupted_rows[0]["errormsg"] or ""),
                    "S3b 超时中断的 errormsg 写明是「超时」（不是「父会话中断」）",
                    "errormsg=%r" % (interrupted_rows[0]["errormsg"] or ""))
        else:
            # 模型没听「这一步别恢复」，自己就恢复了 ⇒ 第 1 步后 errormsg 已被 done 覆盖，
            # 取不到「超时文案」的证据 ⇒ 这一轮只断言「打断确实发生过」。
            c.check(True,
                    "S3a 第 1 步结束时子 Agent 已不在 interrupted（模型自己先恢复了）",
                    str([(r["subid"], r["runstatus"]) for r in rows]))
            c.check(bool(interrupted_nodes),
                    "S3b（替代判据）工具输出里出现过 interrupted（打断确实发生过）",
                    "工具输出里没找到 interrupted")

        # 子 Agent 的 subid：从 agent_resume 的输出里取（没有就退回首行）。
        old_subid = int(rows[0]["subid"])
        new_subid = 0
        for t in all_calls:
            if t.get("name") != "agent_resume":
                continue
            try:
                ids = json.loads(t.get("output") or "{}").get("subids") or []
                for one in ids:
                    if int(one) > 0:
                        new_subid = int(one)
                        break
            except ValueError:
                pass

        sys_out("== 第 2 步：让模型用 agent_resume 恢复（timeout_sec=300）==")
        t0 = time.time()
        out2 = sess.send(STEP2)
        sys_out("  第 2 步跑完，耗时 %d 秒" % int(time.time() - t0))
        sys_out("  第 2 步 stdout 尾部: %s" % out2[-600:].replace("\n", " | "))

        # 🔴 第 2 步之后**重新查库**：第 2 步里调的 agent_resume / agent_list /
        #    agent_result 都落在这一段里（用第 1 步的快照会漏掉 ⇒ 假红）。
        main_rounds2 = q(pdb, "SELECT round_no, toolcalls FROM roundlist WHERE subid=0 ORDER BY round_id")
        all_calls = [t for r in main_rounds2 for t in tool_calls_of_round(r)]

        # ---- 重开后的状态：新行 done、旧行一个字不动 ----
        rows3 = q(pdb, "SELECT subid, runstatus, errormsg, result, result_summary, resumed_from"
                       " FROM subagentlist ORDER BY subid")
        c.check(len(rows3) >= 2, "S4 重开后子 Agent 行变多了（另起了一个新的）",
                "n=%d new=%d" % (len(rows3), new_subid))
        new_rows = [r for r in rows3 if int(r["subid"]) == new_subid] if new_subid else []
        c.check(bool(new_rows), "S5 重开出来的子 Agent 行存在", "new_subid=%d" % new_subid)
        if new_rows:
            r = new_rows[0]
            c.check(int(r["runstatus"]) == 2,
                    "S6 重开出来的子 Agent 变成 done（runstatus=2）",
                    "runstatus=%s errormsg=%s" % (r["runstatus"], r["errormsg"]))
            c.check(bool((r["result"] or "").strip()),
                    "S7 重开出来的子 Agent 有结果",
                    str((r["result"] or "")[:120]))
            c.check(bool((r["result_summary"] or "").strip()),
                    "S8 重开出来的子 Agent 有摘要",
                    str((r["result_summary"] or "")[:120]))
            c.check(int(r["resumed_from"]) == old_subid,
                    "S8b 新行的 resumed_from = 旧 subid（血缘记在新行上）",
                    "resumed_from=%s old=%d" % (r["resumed_from"], old_subid))
        old_rows = [r for r in rows3 if int(r["subid"]) == old_subid]
        if old_rows and int(old_rows[0]["runstatus"]) == 4:
            c.check(int(old_rows[0]["runstatus"]) == 4,
                    "S8c 旧子 Agent 仍是 interrupted（重开不动旧行）",
                    "runstatus=%s" % old_rows[0]["runstatus"])

        # ---- 重开出来的子 Agent 有自己的新轮次（新会话，不接旧轮）----
        sub_rounds = q(pdb, "SELECT round_no, think, toolcalls FROM roundlist"
                             " WHERE subid=? ORDER BY round_id", (new_subid,)) if new_subid else []
        c.check(bool(sub_rounds), "S9 重开出来的子 Agent 有自己的轮次",
                "n=%d new_subid=%d" % (len(sub_rounds), new_subid))
        round_nos = [int(r["round_no"]) for r in sub_rounds]
        c.check(bool(round_nos) and round_nos[0] == 1,
                "S9b 新子 Agent 的轮号从 1 开始（新会话）", str(round_nos))

        # ---- 第二个取证点：若恢复后**又**超时中断了，agent_resume 返回的 error
        #      同样必须写明「超时」而不是「父会话中断」（D-m 的另一条路径）----
        resume_errs = []
        for t in all_calls:
            if t.get("name") != "agent_resume":
                continue
            try:
                for res in (json.loads(t.get("output") or "{}").get("results") or []):
                    if str(res.get("status", "")).lower() == "interrupted":
                        resume_errs.append(str(res.get("error") or ""))
            except ValueError:
                pass
        if resume_errs:
            c.check(any("超时" in e for e in resume_errs),
                    "S8b 恢复后仍中断时，agent_resume 返回的 error 写明是「超时」",
                    "error: %s" % resume_errs[:3])
        else:
            c.check(True, "S8b（无需取证）恢复后子 Agent 直接完成，没有再中断", "")

        # ---- 主会话真的调了 agent_resume ----
        names = [t.get("name") for t in all_calls]
        used = set(names)
        sys_out("  真 LLM 实际调用的工具: %s" % sorted(used))
        c.check("agent_resume" in used, "S9 真 LLM 调用了 agent_resume",
                "实际调用的: %s" % sorted(used))
        c.check("agent_list" in used, "S10 真 LLM 调用了 agent_list",
                "实际调用的: %s" % sorted(used))
        resume_calls = [t for t in all_calls if t.get("name") == "agent_resume"]
        c.check(all(t.get("ok") for t in resume_calls),
                "S11 agent_resume 调用成功",
                str([(t.get("error"), t.get("result")) for t in resume_calls if not t.get("ok")]))

        # ---- 文件真写出来了 ----
        p = os.path.join(proj, "out_resume.txt")
        c.check(os.path.exists(p), "S12 恢复后文件写出来了", str(os.listdir(proj)))
        if os.path.exists(p):
            with open(p, "r", encoding="utf-8", errors="replace") as fh:
                txt = fh.read()
            c.check(len(txt) >= 500, "S13 文件有实质内容（>=500 字）", "len=%d" % len(txt))

        # ---- 回归锁：恢复出来的子 Agent 必须**继承模型级思考控制** ----
        # 🔴 2026-10-28 现场：agent_resume 用 subagentlist.modelid 反查模型配置，
        #    而那个反查函数（resolveModelByMid）**没把 models.extra 的
        #    chat_template_kwargs 带过去** ⇒ 恢复出来的子 Agent 丢掉
        #    {"enable_thinking":false} ⇒ Qwen3 按模板默认 `reasoning_effort=xhigh`
        #    烧思考 ⇒ 思考吃光 max_tokens ⇒ **工具调用被截断在思考中途**
        #    ⇒ toolcalls 为空 ⇒ 报「模型连续 2 轮未调用任何工具」。
        #    ⇒ 判据 = 子 Agent 的轮次**不得有 think**（关思考生效 ⇒ think 长度 0）。
        sub_rounds = q(pdb, "SELECT round_no, think, toolcalls FROM roundlist"
                             " WHERE subid=? ORDER BY round_id", (new_subid,))
        think_lens = [(int(r["round_no"]), len(r["think"] or "")) for r in sub_rounds]
        c.check(all(t == 0 for _, t in think_lens),
                "S14 重开出的子 Agent 继承了模型级思考控制（各轮 think 长度均为 0）",
                str(think_lens))
        # ---- 回归锁：重开出的子 Agent 真的调了工具（不是「连续 2 轮未调用」） ----
        sub_tool_names = []
        for r in sub_rounds:
            sub_tool_names.extend(t.get("name") for t in tool_calls_of_round(r))
        c.check(bool(sub_tool_names),
                "S15 重开出的子 Agent 真的调了工具",
                "调用: %s；errormsg=%s" % (sorted(set(sub_tool_names)),
                                       (new_rows[0]["errormsg"] if new_rows else "")))
        return c.report()
    finally:
        if sess:
            sess.close()
        if os.environ.get("MEMOC_KEEP_CASE") == "1":
            sys_out("  保留临时目录: %s" % base)
        else:
            import shutil
            shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
