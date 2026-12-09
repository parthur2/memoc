# -*- coding: utf-8 -*-
"""真 LLM 子 Agent 闸门的落库断言（R1~R22）与任务书文案。"""
import json
import os

from sub_agent_e2e_lib import q, round_rows, subagent_rows

from .case_setup import REQUIRED_TOOLS

# 🔴 任务书：点名**要用哪些能力**，但**不写死调用顺序**（顺序由模型自己决定）。
#    写法上只说「要查清 X 就用相应工具」，工具名不硬塞进顺序约束里 ——
#    否则就退化成「模型照抄剧本」，测不到「模型自己找工具」这件事。
#
# 🔴 为什么必须**逼出并行场景**（真 LLM 第一版只调了 agent_invoke）：
#    只派一个子 Agent 时，agent_invoke（同步阻塞到完成）就够了 ⇒ 模型**不需要**
#    agent_spawn / agent_wait ⇒ 测不到那两条路。
#    所以任务里明说「两件互不相干的事**同时**派」⇒ 模型才会选 spawn + wait。
#
# 🔴 **并发度必须卡在 2**（2026-10-28 改）：llama.cpp 服务端总上下文 16384，
#    而 memoc 带 22 个工具 schema 的请求 prompt 就有 7360 tokens。
#    3 个请求同时在飞（scheduler + 2 worker = 18360）⇒ 必然撞服务端上下文上限。
#    现在的写法让峰值并发 = scheduler + 1 worker：
#      第 1 轮 agent_invoke（**阻塞**到完成 ⇒ 此刻只有 1 个 worker 在飞）
#      第 2 轮 agent_spawn 派 **1 个** worker（立即返回 ⇒ 下一轮才 wait）
#    ⇒ 全程并发 ≤ 2 ⇒ 7360 + 4583 + 输出 ≈ 13000 < 16384。
#    顺带覆盖 agent_invoke（scheduler.yaml 协议第 1 步「分解需求」就用它）。
# 🔴 第 2 步**点名 agent_spawn**：真模型在「只有一件事」时必然选 agent_invoke（同步阻塞），
#    于是 agent_spawn 这条路根本不会被走到（2026-10-28 第一版真 LLM 实测：8/9 个工具覆盖，
#    唯独 agent_spawn 没被调用）。scheduler.yaml 的协议第 3 步本来就写了「能并行的用
#    agent_spawn」⇒ 这里只是把「并行派发」这个前提显式交给模型。
TASK_PROMPT = (
    "请用子 Agent 完成一件事，并全程用工具自证：\n"
    "1) 先派一个子 Agent 去分析一下需求要点（让它把要做的步骤列出来）；\n"
    "2) 再派一个子 Agent 去写说明文档 out_real.txt，"
    "内容必须包含「真LLM验证通过」；这一步请用 agent_spawn 派发"
    "（并行派发，不要用 agent_invoke 阻塞等待），派出去之后用 agent_wait 等它完成并取回结果；\n"
    "3) 列出本会话的子 Agent 清单，确认它们的状态；\n"
    "4) 把其中一个子 Agent 的执行历史查出来（它跑了几轮、调了什么工具）；\n"
    "5) 再取一次那个子 Agent 的结果做核对；\n"
    "6) 查一下当前会话的会话列表、这个会话的消息列表、以及这个会话的轮次列表；\n"
    "7) 最后用一段话总结：子 Agent 各自干了什么、文件写没写出来。"
)


def tool_calls_in_round(row):
    try:
        return json.loads(row["toolcalls"] or "[]")
    except ValueError:
        return []


def check_cli(c, res):
    """R1/R2：CLI 正常退出 + 会话正常收尾。"""
    c.check(res.returncode == 0, "R1 CLI 正常退出", "rc=%s err=%s" %
            (res.returncode, (res.stderr or "")[-500:]))
    c.check("##finish##ok" in (res.stdout or ""),
            "R2 会话正常收尾", (res.stdout or "")[-300:])


def check_subagents(c, pdb):
    """R4~R8：子 Agent 真被派出去过且跑完了。返回 subs 列表。"""
    subs = subagent_rows(pdb)
    c.check(len(subs) >= 2, "R4 真 LLM 派出了 >=2 个子 Agent（并行场景）",
            "n=%d" % len(subs))
    if not subs:
        return None
    sub = subs[0]
    c.check(int(sub["subid"]) > 0, "R5 子 Agent 的 subid>0", str(sub["subid"]))
    c.check(int(sub["runstatus"]) == 2,
            "R6 子 Agent 跑完了（done）",
            "runstatus=%s errormsg=%s" % (sub["runstatus"], sub["errormsg"]))
    c.check(bool((sub["result"] or "").strip()),
            "R7 子 Agent 的结果非空", str((sub["result"] or "")[:80]))
    c.check(bool((sub["result_summary"] or "").strip()),
            "R8 子 Agent 的摘要非空", str((sub["result_summary"] or "")[:80]))
    return sub


def check_files(c, proj):
    """R9/R10：子 Agent 真把文件写出来了，且含任务要求的标记。"""
    files = sorted(os.listdir(proj))
    c.check(any(f.startswith("out_real") for f in files),
            "R9 子 Agent 真把文件写出来了", str(files))
    hits = {}
    for f in files:
        if not f.startswith("out_real"):
            continue
        try:
            with open(os.path.join(proj, f), "r", encoding="utf-8",
                      errors="replace") as fh:
                hits[f] = fh.read()
        except OSError:
            pass
    c.check(any("真LLM验证通过" in v.replace(" ", "") for v in hits.values()),
            "R10 第一个文件含任务要求的标记", str(list(hits)))


def check_tool_usage(c, pdb, main_calls, used):
    """R10b~R10d / R11 / R12 / R12b：调度与查询工具的调用覆盖。"""
    # 🔴 spawn 的 tasks 是**数组参数** ⇒ 这里顺便验证「数组参数真能序列化过去」
    #    （XML 正文协议会把参数值全当字符串，数组要能从 JSON 文本还原 —— 那是另一条路）。
    spawn_calls = [t for t in main_calls if t.get("name") == "agent_spawn"]
    c.check(bool(spawn_calls), "R10b 真 LLM 调用了 agent_spawn",
            "实际调用的: %s" % sorted(used))
    c.check(all(t.get("ok") for t in spawn_calls),
            "R10c agent_spawn 调用成功",
            str([(t.get("error")) for t in spawn_calls if not t.get("ok")]))
    spawn_tasks = []
    for t in spawn_calls:
        args = t.get("input")
        if isinstance(args, str):
            try:
                args = json.loads(args)
            except ValueError:
                args = {}
        if not isinstance(args, dict):
            args = {}
        v = args.get("tasks")
        if isinstance(v, list):
            spawn_tasks.extend(v)
    c.check(len(spawn_tasks) >= 1,
            "R10d agent_spawn 的 tasks 数组参数传对了（至少 1 个任务）",
            "spawn_calls=%d tasks=%d" % (len(spawn_calls), len(spawn_tasks)))

    # 10 个新增内置工具 —— 逐个真实验证「模型真的调到了，且调用成功」。
    for tn in REQUIRED_TOOLS:
        c.check(tn in used, "R11.%s 真 LLM 调用了 %s" % (tn, tn),
                "实际调用的: %s" % sorted(used))
    # 🔴 只断言**调度/查询工具**全部成功。
    #    执行类工具（file_read 等）失败是**正常的**——模型在反向验证时文件可能还没落盘
    #    （先读后写、或读了另一个还没生成的子 Agent 的文件）⇒ 那是模型的探索行为，不是缺陷。
    sched_calls = [t for t in main_calls if t.get("name") in REQUIRED_TOOLS]
    c.check(len(sched_calls) >= len(REQUIRED_TOOLS),
            "R12 调度/查询工具的调用次数够（每个至少一次）",
            "n=%d 各工具次数=%s" % (len(sched_calls),
                                   {n: sum(1 for t in sched_calls if t.get("name") == n)
                                    for n in REQUIRED_TOOLS}))
    c.check(all(t.get("ok") for t in sched_calls),
            "R12b 调度/查询工具的调用全部成功",
            str([(t.get("name"), t.get("error")) for t in sched_calls if not t.get("ok")]))


def check_round_isolation(c, rounds, sub, main_rounds):
    """R13~R16：轮次隔离（子 Agent 的轮不混进主会话）。"""
    child_rounds = [r for r in rounds if int(r["subid"]) > 0]
    c.check(len(child_rounds) >= 1,
            "R13 有子 Agent 的轮次行（subid>0）", "n=%d" % len(child_rounds))
    c.check(all(int(r["msg_id"]) == 0 for r in child_rounds),
            "R14 子 Agent 轮次 msg_id=0（不挂父会话消息）",
            str([(r["round_no"], r["msg_id"]) for r in child_rounds]))
    c.check(all(int(r["conv_id"]) == int(sub["conv_id"]) for r in child_rounds),
            "R15 子 Agent 轮次 conv_id = 父会话 conv_id",
            str(sorted(set(int(r["conv_id"]) for r in child_rounds))))
    c.check(all(int(r["subid"]) == 0 for r in main_rounds),
            "R16 主会话轮次全是 subid=0")


def check_conv_msgs(c, pdb):
    """R17/R18：会话与消息落库。"""
    msgs = q(pdb, "SELECT msg_id, conv_id FROM messagelist")
    c.check(len(msgs) >= 2, "R17 主会话消息落库", "n=%d" % len(msgs))
    convs = q(pdb, "SELECT conv_id FROM conversationlist")
    c.check(len(convs) == 1, "R18 只有 1 个会话（子 Agent 不新建会话）", str(convs))


def check_toolcalls(c, pdb):
    """R19~R21：toolcalls 明细表（落库路由表是否真的在跑）。"""
    # 🔴 这条锁的是 2026-10-28 修的缺口：交付目录拿到**旧版** event_to_store.yaml
    #    ⇒ ToolCallReported 的 args 个数与代码要求的 argc 对不上 ⇒ 事件不派发
    #    ⇒ toolcalls 明细表**永远是空的**（而 roundlist 有数据 ⇒ 更难看出是路由断了）。
    tc_rows = q(pdb, "SELECT tool_name, subid FROM toolcalls ORDER BY toolcall_id")
    c.check(len(tc_rows) >= 1,
            "R19 工具调用明细表有数据（落库路由表生效）",
            "toolcalls=%d 行（0 = 路由表没生效）" % len(tc_rows))
    c.check(any(int(r["subid"]) > 0 for r in tc_rows),
            "R20 子 Agent 的工具调用 subid>0（与主会话隔离）",
            str(sorted(set(int(r["subid"]) for r in tc_rows))))
    c.check(any(int(r["subid"]) == 0 for r in tc_rows),
            "R21 主会话的工具调用 subid=0",
            str(sorted(set(int(r["subid"]) for r in tc_rows))))


def check_think(c, pdb):
    """R22：回归锁 —— 模型级思考控制必须下发到**每一轮**（含子 Agent）。"""
    # 🔴 2026-10-28 现场：子 Agent 按 mid 反查模型配置时丢了 models.extra 的
    #    chat_template_kwargs ⇒ 子 Agent 丢掉 {"enable_thinking":false}
    #    ⇒ Qwen3 按模板默认 `reasoning_effort=xhigh` 烧思考
    #    ⇒ 工具调用被截断在思考中途 ⇒ toolcalls 为空 ⇒ 「模型什么都没干」。
    #    判据 = 落库的每一轮 think 都应为空（关思考生效）。
    think_rows = q(pdb, "SELECT subid, round_no, think FROM roundlist ORDER BY round_id")
    bad_think = [(int(r["subid"]), int(r["round_no"]), len(r["think"] or ""))
                 for r in think_rows if len(r["think"] or "") > 0]
    c.check(not bad_think,
            "R22 每一轮都没有模型思考输出（思考控制下发到主会话与子 Agent）",
            "有 think 的轮次: %s" % bad_think[:8])


def collect_main_calls(rounds):
    """取主会话（subid=0）的全部工具调用。"""
    main_rounds = [r for r in rounds if int(r["subid"]) == 0]
    main_calls = []
    for r in main_rounds:
        main_calls.extend(tool_calls_in_round(r))
    return main_rounds, main_calls


def load_rounds(pdb):
    return round_rows(pdb)
