# -*- coding: utf-8 -*-
"""verify_sub_agent_human_real_llm.py —— 「像人一样用」子 Agent 的**真 LLM** 闸门。

被测需求：`doc/product/official/agent/sub_agent_scheduler.md`。

🔴 **与另外两条真 LLM 闸门的区别**（这三条各测一件事，缺一条就有一类缺陷测不出来）：
  verify_sub_agent_real_llm.py        = 一条任务书干到底 ⇒ 测「模型能不能用起来」
  verify_sub_agent_resume_real_llm.py = 两条固定输入       ⇒ 测「中断→恢复」机制
  **本脚本**                            = 同一个会话里逐句聊天 ⇒ 测「**像人一样用**」

🔴 **本脚本到底测什么**（三条真 LLM 闸门都测不到的）：
  1. **模型自己找工具**：输入是**人话**，**不点名任何工具名**。
     真模型在「没被点名」时能不能自己发现该用哪个工具 —— 这是产品实际用法。
     （前两条闸门要么点名工具、要么给结构化任务书 ⇒ 模型是被推着走的。）
  2. **多轮上下文延续**：第 2 轮说「刚才那个」，模型得知道「刚才那个」指谁
     ⇒ 证明是**同一进程、同一个会话、同一份上下文**（不是每轮重开一个会话）。
  3. **每一轮都是完整的一次「人 → 模型 → 人」往返**：
     人话进 ⇒ 普通话出 ⇒ 下一句人话基于上一句回答（脚本按**库里真实状态**分支，
     不是预先写死的顺序）。

🔴 **自适应是真的自适应**：每轮结束后脚本去 project.db 读子 Agent 的**真实状态**，
   再决定下一句问什么（跑完了 / 还在跑 ⇒ 人会问的话不一样）。
   ⇒ 脚本不预设「模型第 N 轮一定调第 N 个工具」。

跑法：python test/scripts/verify_sub_agent_human_real_llm.py
前置：llama.cpp server 已在 http://127.0.0.1:8091 跑着（curl --noproxy '*' .../v1/models 能回）。
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
环境变量：
  MEMOC_HUMAN_ROUNDS  跑几轮对话（默认 4；调试时可设 2 先探路）
  MEMOC_KEEP_CASE=1   保留临时目录（取证用：LLM 请求体在日志里）
"""
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sub_agent_e2e_lib import (  # noqa: E402
    EXE, Checker, q, round_rows, subagent_rows, toolcall_rows, sys_out,
)
import verify_sub_agent_real_llm as R  # noqa: E402

# 🔴 端点配置由 R 统一加载（本地 llama.cpp / 远端 MiMo），本脚本直接用 R 的全局变量。
sys_out("  " + ("真 LLM 端点: %s | 模型: %s" % (R.REAL_LLM_BASE, R.REAL_LLM_MODEL)))

# 真模型一轮几十秒～几分钟 ⇒ 每轮给足预算。
# 🔴 第 1 轮实测 1479 秒（派 2 个子 Agent + 40 个 round + 6 次上下文压缩）⇒ 预算不能低于 1800。
# 🔴 **单轮超时 = 600 秒**（与产品侧「单轮 LLM 总时长上限」同值，见
#    `kDefaultRoundTimeoutMs`）。原来写 2400 秒 ⇒ 一轮病态就把闸门整个拖死
#    （2026-10-28 实测：第 1 轮跑满 40 分钟被外层 timeout 砍掉，后 3 轮根本没开始）。
#    超出一轮上限本身就是异常 ⇒ 快速失败 + 保留现场，比慢慢等更有取证价值。
ROUND_TIMEOUT = 600

# ---------------------------------------------------------------- 人话脚本
# 🔴 **全部不含任何工具名**（agent_spawn / agent_wait / agent_list … 一个都不出现）。
#    出现工具名就退化成「照着剧本念」，测不到「模型自己找工具」这件事。

# 第 1 轮：交代一件事，但**不说是几件事、也不说怎么分工** —— 人就是这么说的。
# 🔴 **任务重量分两档**（2026-10-28 实测）：
#   默认「轻档」：产出**短文本**，不检索真实产品、不要求控字数。
#   「重档」（MEMOC_HUMAN_TASK=heavy）= 原来的产品说明稿任务：模型会为「字数/事实」
#     反复读文件、查字数、改文件（实测子 Agent 调了 **173 次**工具、跑了 **50 轮**，
#     中间还撞满 10 分钟单轮上限）⇒ 闸门第 1 轮就拖到 40 分钟超时。
#   ⇒ 重档留作压力档（默认不跑）；本闸门要测的是「模型自己找工具 / 同一会话追问 /
#     复用子 Agent」，与产出物大小无关。
STEP1_LIGHT = ("我要做一份活动策划：得先有人把要点理清楚，再有人把方案写出来。"
               "这两件事不搭边，你安排人来干吧。")
STEP1_HEAVY = ("我要写一份产品说明稿：得先有人把要点理清楚，再有人把文档写出来。"
               "这两件事不搭边，你安排人来干吧。")
STEP1 = STEP1_HEAVY if os.environ.get("MEMOC_HUMAN_TASK") == "heavy" else STEP1_LIGHT

# 第 2 轮：问「刚才那个」—— 人对刚发生的对话的指代。分支由**真实状态**决定。
STEP2_DONE = "刚才干活那个一共跑了几步、每步都干了什么？我想看它的过程。"
STEP2_BUSY = "刚才那个还在跑吗？跑完了没有？"
STEP2_NONE = "刚才你说安排人干，现在人呢？干到哪一步了？"

# 第 3 轮：验收。
STEP3_DONE = "它最后交出来的东西呢？拿出来我核对一下。"
STEP3_BUSY = "那它交出来的东西先给我看看，跑完再补。"

# 第 4 轮：随便查查这个会话自己的历史。
STEP4 = "顺便把这个会话到现在记了几轮、说过哪些消息也列一下。"

# 调度/查询类工具（本次需求的 10 个）。用于断言「模型自主用到了哪几个」。
SCHED_TOOLS = {
    "agent_invoke", "agent_spawn", "agent_wait", "agent_resume",
    "agent_list", "agent_result", "agent_history",
    "conv_list", "conv_messages", "conv_roundlist",
}
# 「读子 Agent / 读会话」的查询类工具。
QUERY_TOOLS = {
    "agent_list", "agent_result", "agent_history",
    "conv_list", "conv_messages", "conv_roundlist",
}
# 「派活」类工具。
SPAWN_TOOLS = {"agent_invoke", "agent_spawn"}


class CliSession:
    """`--stdin-loop` 模式的 CLI 进程：像人一样逐条输入，逐条等 ##finish##。"""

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

    def send(self, text, timeout=ROUND_TIMEOUT):
        """喂一条人话，等这一轮收尾（##finish##）后返回本轮 stdout。"""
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


def visible_text(chunk):
    """从一轮 stdout 里抽出「模型说给人听的话」（去掉协议行与错误行）。"""
    out = []
    for line in chunk.splitlines():
        s = line.strip()
        if not s:
            continue
        if s.startswith("##"):
            continue
        out.append(line)
    return "\n".join(out).strip()


def find_project_db(storage):
    import glob
    hits = glob.glob(os.path.join(storage, "*", "*", "project.db"))
    return hits[0] if hits else None


def sub_state(pdb):
    """读子 Agent 的真实状态：返回 (总数, 已完成数, 运行中数, 是否存在被中断的)。"""
    if not pdb or not os.path.exists(pdb):
        return (0, 0, 0, False)
    try:
        rows = subagent_rows(pdb)
    except Exception:
        return (0, 0, 0, False)
    done = sum(1 for r in rows if int(r["runstatus"]) == 2)
    busy = sum(1 for r in rows if int(r["runstatus"]) == 1)
    interrupted = any(int(r["runstatus"]) == 4 for r in rows)
    return (len(rows), done, busy, interrupted)


def tools_by_turn(pdb):
    """按「第几轮对话」把工具调用分组。

    🔴 **为什么用增量法而不是「按 msg_id 分组」**：
       CLI 的 `agent_cli.cpp` 里 ctx.message_id 是**固定占位 1**（桌面端才是每轮更新，
       见 midware/chat/chat_assemble.cpp）⇒ 多轮聊天的轮次行**全挂 msg_id=1**
       ⇒ 按 msg_id 分组会把 4 轮对话的轮次全并到同一组。
       增量法（记录每轮开始前的最大 toolcall_id ⇒ 该轮新增的就是该轮的）与实现无关。
    """
    return {}


def snapshot(pdb):
    """取当前库的最大 toolcall_id / round_id（增量归属用）。

    🔴 **坑（2026-10-28 实测，害得本闸门假红 3 项）**：
       `q()` 返回的是 **list[dict]**（见 sub_agent_e2e_lib.q），
       所以 `q(...)[0][0]` 会抛 **KeyError**（dict 不能用整数下标取值）——
       而原来的 `except Exception: return (0, 0)` 把它**静默吞掉**，
       于是增量起点恒为 0 ⇒ 每轮都把**全部历史**工具调用算进本轮
       ⇒ 派活次数被重复累计 ⇒ H12/H13 假红、工具种类统计失真。
       ⚠️ 同名不同义：`smoke_persist_4tables.py` 里**自己定义**的 `q()`
          返回的是 tuple 列表 ⇒ 那里 `[0][0]` 是对的。抄代码时别串。
    """
    if not pdb or not os.path.exists(pdb):
        return (0, 0)
    # 🔴 用 dict 取值（q 返回 list[dict]）；**不静默兜底**：查不到就取 0 并照常走。
    tc_rows = q(pdb, "SELECT max(toolcall_id) AS mx FROM toolcalls")
    rd_rows = q(pdb, "SELECT max(round_id) AS mx FROM roundlist")
    tc = tc_rows[0].get("mx") if tc_rows else None
    rd = rd_rows[0].get("mx") if rd_rows else None
    return (int(tc or 0), int(rd or 0))


def new_tool_calls(pdb, since_tc):
    """返回 toolcall_id > since_tc 的**主会话**工具调用行（subid=0）。

    🔴 为什么要按 subid 过滤：子 Agent 的工具调用落在**同一张表** ⇒ 不滤的话
       第 1 轮（增量起点为 0）的统计会把子 Agent 的 file_read/shell 也算成
       「调度者用的工具」⇒ 统计失真。
    """
    if not pdb or not os.path.exists(pdb):
        return []
    return [t for t in toolcall_rows(pdb)
            if int(t["toolcall_id"]) > since_tc and int(t["subid"]) == 0]


def pick_step(idx, state):
    """按**真实状态**挑下一句人话（自适应，不是预先写死的顺序）。"""
    total, done, busy, interrupted = state
    if idx == 0:
        return STEP1
    if idx == 1:
        if total == 0:
            return STEP2_NONE
        if busy > 0:
            return STEP2_BUSY
        return STEP2_DONE
    if idx == 2:
        if total == 0:
            return STEP3_DONE
        if busy > 0 and done == 0:
            return STEP3_BUSY
        return STEP3_DONE
    return STEP4


def main():
    c = Checker()
    sys_out("== 探测真 LLM ==")
    probe = R.probe_llm()
    if not probe:
        sys_out("  真 LLM 不可用（%s）⇒ 跳过本闸门" % R.REAL_LLM_BASE)
        return 0
    sys_out("  真 LLM 可用: %s" % probe)
    # 🔴 **用配置指定的模型，不拿 /models 列表的第一个**：
    #    MiMo 的 /models 第一个是 `mimo-v2.5-asr`（**语音**模型）⇒ 拿它去跑
    #    文本对话会被服务端拒（model not found / 不支持 chat）。
    #    只在「没显式指定」时才回落到探测结果。
    if not os.environ.get("MEMOC_TEST_LLM_MODEL"):
        R.REAL_LLM_MODEL = probe

    rounds_total = int(os.environ.get("MEMOC_HUMAN_ROUNDS", "4") or 4)
    base, proj, storage, reg = R.make_case()
    sess = None
    # 🔴 放在 try 之前：finally 里要落盘取证，超时/异常时也得能取到已产生的部分。
    transcript = []          # [(人话, 模型答)] —— 事后打给人看
    turn_tools = []          # 每轮对话用到的工具名
    finish_ok = []
    raw_chunks = []          # 每轮 stdout 原文（取证用）
    try:
        sess = CliSession(storage, proj)
        pdb = find_project_db(storage)

        for idx in range(rounds_total):
            # 🔴 project.db 是 **CLI 启动后**才建的 ⇒ 每轮都要重新定位一次。
            #    （第一版在这里定位一次就固定住 ⇒ 拿到 None ⇒ 后续断言全跳过。）
            pdb = find_project_db(storage)
            state = sub_state(pdb)
            before_tc = snapshot(pdb)[0]      # 增量起点：本轮之前已有的最大 toolcall_id
            text = pick_step(idx, state)
            sys_out("== 第 %d 轮（子 Agent 现状：共 %d / 完成 %d / 在跑 %d）==" %
                    (idx + 1, state[0], state[1], state[2]))
            sys_out("  人话：%s" % text)
            t0 = time.time()
            chunk = sess.send(text)
            elapsed = int(time.time() - t0)
            raw_chunks.append(chunk)
            said = visible_text(chunk)
            transcript.append((text, said))
            ok = "##finish##ok" in chunk
            finish_ok.append(ok)
            # 🔴 **轮结束后必须重新定位 project.db**：第 1 轮开始时 CLI 还没建库 ⇒
            #    此刻的 pdb 是 None ⇒ 增量统计会拿到空集（第一版实测「第 1 轮工具=[]」）。
            pdb = find_project_db(storage)
            # 本轮新增的工具调用（增量法：与实现无关，不依赖 msg_id）
            names = [t["tool_name"] for t in new_tool_calls(pdb, before_tc)]
            turn_tools.append(names)
            sys_out("  耗时 %d 秒，收尾=%s，本轮工具=%s" %
                    (elapsed, "ok" if ok else "fail", sorted(set(names))))
            sys_out("  模型答：%s" % (said[:400] + ("…" if len(said) > 400 else "")))
            if not ok:
                sys_out("  stderr 尾巴：%s" % (sess.stderr()[-400:] if sess.stderr() else ""))

        # ---------------------------------------------------------- 逐轮断言
        for i, ok in enumerate(finish_ok):
            c.check(ok, "H1.%d 第 %d 轮正常收尾" % (i + 1, i + 1))
        for i, (q_, a_) in enumerate(transcript):
            c.check(len(a_) >= 10,
                    "H2.%d 第 %d 轮有实质回复（不是空/只有协议块）" % (i + 1, i + 1),
                    "回复长度=%d：%r" % (len(a_), a_[:120]))
        # 错误行（##error##）不该出现在「人怎么用」的正常路径上。
        err_lines = [ln for ln in sess.stdout().splitlines() if ln.strip().startswith("##error##")]
        c.check(not err_lines, "H3 全程没有 ##error##（没有轮次失败）", str(err_lines[:5]))
        # 🔴 上下文超限是**部署前提**问题，不是模型坏了 ⇒ 报清楚要改什么。
        for ln in err_lines:
            if "exceeds the available context size" in ln:
                sys_out("  [前提] 服务端**每槽**上下文不够（请求 %s）⇒ 改 llama-server 的 "
                        "-c/--parallel（每槽 = -c ÷ --parallel），建议 -c 65536 --parallel 2 "
                        "（每槽 32768）或 -c 101072 --parallel 2（每槽 50536）。" % ln[:160])

        # ---------------------------------------------------------- 汇总断言
        if not pdb or not os.path.exists(pdb):
            c.check(False, "H4 项目库存在", str(storage))
            return c.report()

        groups = tools_by_turn(pdb)
        all_tools = []
        for names in turn_tools:
            all_tools.extend(names)
        used = set(all_tools)
        sys_out("  每轮对话实际调用的工具:")
        for i, names in enumerate(turn_tools):
            sys_out("    第 %d 轮: %s" % (i + 1, sorted(set(names))))

        # 模型**自己**找到了调度/查询工具（人话里一个工具名都没提）。
        # 🔴 **H5 从「工具种类数阈值」改成「场景判据」**（2026-10-28）：
        #    原判据 = 「自主用到 >=3 种调度/查询工具」，把「用了几种」当成了
        #    「会不会用」的指标 —— 过强，且与真实行为不符：第 4 轮问「本会话记了几轮」
        #    时答案本来就在上下文里，**不查才是对的**（模型确实直接答了）。
        #    改成两条有客观依据的：
        #      H5a 第 1 轮人话明确要求「安排人来干」⇒ 必须用到调度类工具；
        #      H5b 第 2 轮问「刚才那个跑了几步」⇒ 答案**不在上下文里** ⇒ 必须查库。
        dispatch_tools = {"agent_invoke", "agent_spawn", "agent_wait", "agent_resume"}
        c.check(bool(used & dispatch_tools),
                "H5a 模型自主用了调度类工具（第 1 轮人话要求「安排人来干」）",
                "实际用到: %s" % sorted(used))
        c.check(len(used & SCHED_TOOLS) >= 2,
                "H5c 自主用到的调度/查询工具种类 >=2（派活 + 查询是最低门槛）",
                "实际用到: %s" % sorted(used))
        if len(turn_tools) >= 2:
            c.check(bool(set(turn_tools[1]) & QUERY_TOOLS),
                    "H5b 第 2 轮追问「刚才那个跑了几步」时确实查了库（答案不在上下文里）",
                    "第 2 轮工具=%s" % sorted(set(turn_tools[1])))
        c.check(bool(used & QUERY_TOOLS),
                "H6 模型自主用了查询类工具（查子 Agent / 查会话）",
                "实际用到: %s" % sorted(used))

        # 子 Agent 真被派出去过，且跑完了。
        subs = subagent_rows(pdb)
        c.check(len(subs) >= 1, "H7 真 LLM 派出了 >=1 个子 Agent", "n=%d" % len(subs))
        done_subs = [r for r in subs if int(r["runstatus"]) == 2]
        c.check(len(done_subs) >= 1, "H8 至少 1 个子 Agent 跑完了（done）",
                "状态分布: %s" % {int(r["runstatus"]) for r in subs})
        c.check(all(bool((r["result"] or "").strip()) for r in done_subs),
                "H9 跑完的子 Agent 结果非空",
                str([(r["subid"], (r["result"] or "")[:40]) for r in done_subs]))
        c.check(all(bool((r["result_summary"] or "").strip()) for r in done_subs),
                "H10 跑完的子 Agent 摘要非空",
                str([(r["subid"], (r["result_summary"] or "")[:40]) for r in done_subs]))

        # 派活次数：第 1 轮至少 1 次；后面的追问轮不该「从头再派一遍」。
        spawn_per_turn = [sum(1 for n in names if n in SPAWN_TOOLS) for names in turn_tools]
        total_spawn = sum(spawn_per_turn)
        c.check(total_spawn >= 1, "H11 至少派过 1 次活", "每轮派活次数=%s" % spawn_per_turn)
        c.check(total_spawn <= 4, "H12 派活次数没失控（<=4）",
                "每轮派活次数=%s" % spawn_per_turn)
        if len(turn_tools) >= 3:
            c.check(sum(spawn_per_turn[1:]) <= 1,
                    "H13 追问轮没有重复派活（复用上一轮的子 Agent）",
                    "每轮派活次数=%s" % spawn_per_turn)

        # 同一个会话：多轮聊天必须落在**同一个会话**里。
        convs = q(pdb, "SELECT conv_id FROM conversationlist")
        c.check(len(convs) == 1, "H14 4 轮聊天只在 1 个会话里（没重开会话）", str(convs))
        msgs = q(pdb, "SELECT msg_id FROM messagelist")
        c.check(len(msgs) >= rounds_total,
                "H15 每轮人话都落了一条用户消息",
                "消息数=%d 轮数=%d" % (len(msgs), rounds_total))

        # subid 隔离：子 Agent 的轮与工具调用不进主会话视图。
        rounds = round_rows(pdb)
        main_rounds = [r for r in rounds if int(r["subid"]) == 0]
        child_rounds = [r for r in rounds if int(r["subid"]) > 0]
        c.check(len(child_rounds) >= 1, "H16 有子 Agent 的轮次行（subid>0）",
                "n=%d" % len(child_rounds))
        c.check(all(int(r["msg_id"]) == 0 for r in child_rounds),
                "H17 子 Agent 轮次 msg_id=0（不挂主会话消息）")
        c.check(all(int(r["conv_id"]) == int(convs[0]["conv_id"]) for r in child_rounds),
                "H18 子 Agent 轮次 conv_id = 主会话 conv_id",
                str(sorted(set(int(r["conv_id"]) for r in child_rounds))))
        c.check(all(int(r["subid"]) == 0 for r in main_rounds),
                "H19 主会话轮次全是 subid=0")

        # toolcalls 明细表：落库路由表是否真的在跑。
        tc = toolcall_rows(pdb)
        c.check(len(tc) >= 1, "H20 toolcalls 明细表有数据（落库路由表生效）",
                "toolcalls=%d 行（0 = 路由表没生效）" % len(tc))
        c.check(any(int(t["subid"]) > 0 for t in tc), "H21 子 Agent 的工具调用 subid>0",
                str(sorted(set(int(t["subid"]) for t in tc))))
        c.check(any(int(t["subid"]) == 0 for t in tc), "H22 主会话的工具调用 subid=0",
                str(sorted(set(int(t["subid"]) for t in tc))))

        # 回归锁：思考控制必须下发到每一轮（含子 Agent）。
        # 🔴 round_rows() 的 SELECT 里**没有 think 列** ⇒ 直接查 SQL。
        think_rows = q(pdb, "SELECT subid, round_no, think FROM roundlist ORDER BY round_id")
        bad_think = [(int(r["subid"]), int(r["round_no"]), len(r["think"] or ""))
                     for r in think_rows if len(r["think"] or "") > 0]
        c.check(not bad_think, "H23 每一轮都没有模型思考输出（思考控制下发到主会话与子 Agent）",
                "有 think 的轮次: %s" % bad_think[:8])

        # 上下文延续（软）：第 2 轮之后的回答里应能看到「上一轮子 Agent」的痕迹。
        #    模型措辞不稳定 ⇒ 只提示，不计失败。
        if len(transcript) >= 2:
            tail = "\n".join(a for _, a in transcript[1:])
            if not re.search(r"子\s*Agent|步骤|轮|文件|要点|说明", tail):
                sys_out("  [提示] 追问轮的回答里没看出上下文延续的痕迹（不判失败）：%r" % tail[:200])

        # 协议标签泄漏（取证项）：CLI 的 stdout 层有 ProtocolTagFilter，
        #   期望「<resultsummary> 这类标签不出现、内容保留」。
        #   先当提示：真模型偶尔会吐不完整标签形态，滤不掉未必是实现的错。
        leaked = []
        for i, ch in enumerate(raw_chunks):
            for m in re.finditer(r"</?resultsummary[^>]*>", ch):
                leaked.append((i + 1, m.group(0)))
        if leaked:
            sys_out("  [提示] stdout 里出现了未过滤的协议标签：%s" % leaked[:5])
        else:
            sys_out("  [OK] stdout 里没有泄漏协议标签")

        # 取证：每轮 stdout 原文落盘（**已挪到 finally**，超时时也要留下现场）。

        # ------------------------------------------------------------------
        sys_out("")
        sys_out("== 人机对话实录（人话 / 模型答）==")
        for i, (q_, a_) in enumerate(transcript):
            sys_out("  ── 第 %d 轮 ──" % (i + 1))
            sys_out("  人：%s" % q_)
            sys_out("  模型：%s" % (a_[:600] + ("…" if len(a_) > 600 else "")))
        return c.report()
    finally:
        # 🔴 **取证落盘放 finally**：超时时（SystemExit）try 块后半段不会执行，
        #    现场就只剩一个空目录 ⇒ stdout 原文丢了，最关键的证据没了。
        try:
            tdir = os.path.join(base, "human_transcript")
            os.makedirs(tdir, exist_ok=True)
            for i, ch in enumerate(raw_chunks):
                with open(os.path.join(tdir, "round_%d.txt" % (i + 1)), "w",
                          encoding="utf-8") as fh:
                    fh.write(ch)
            with open(os.path.join(tdir, "transcript.txt"), "w", encoding="utf-8") as fh:
                for i, (q_, a_) in enumerate(transcript):
                    fh.write("──── 第 %d 轮 ────\n人：%s\n模型：%s\n\n"
                             % (i + 1, q_, a_))
        except Exception:
            pass
        if os.environ.get("MEMOC_KEEP_CASE") == "1":
            sys_out("  保留临时目录: %s" % base)
        else:
            shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
