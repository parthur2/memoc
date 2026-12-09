# -*- coding: utf-8 -*-
# proc_tools_asserts.py —— 子程序工具真 LLM 测试的断言层（任务定义 / 各维度断言 / 收尾轮）。
# 从 verify_proc_tools.py 拆出（单文件 30KB 红线）；基础设施在 proc_tools_lib.py，主流程在 verify_proc_tools.py。

import asyncio
import glob
import json
import os
import re
import time

from proc_tools_lib import (
    APP_PROC,
    LONGRUN,
    LONGRUN_EXE,
    RUN,
    SBX,
    SHELL_ARGS,
    SHELL_EXE,
    TOKEN,
    call,
    check,
    count_exe,
    evid,
    find_session_db,
    info,
    log,
    mark_calls,
    mark_uncovered,
    not_called,
    pid_alive,
    pid_from_text,
    round_system_prompts,
    send_wait,
    tool_calls,
    wait_round_done,
)

# ---------------- 任务定义 ----------------

TASK_SHELL_OK = (
    "请用 shell 工具执行下面这一条命令，原样执行，不要加任何别的命令，也不要改写它：\n"
    "echo " + TOKEN + "\n任务编号 SO" + RUN)

TASK_SHELL_TIMEOUT = (
    "请用 shell 工具执行下面这条命令，它会一直运行不会自己结束。"
    "调用 shell 工具时把 timeout_ms 设成 3000（3 秒超时），让它超时退出。\n"
    + LONGRUN + "\n任务编号 ST" + RUN)

TASK_PROC_RUN_SYNC = (
    "请用 proc_run 工具启动下面这个程序并等它跑完（wait 传 true，不要传 timeout_ms）：\n"
    "exe 填 " + SHELL_EXE + "，args 填 /d /c \"echo " + TOKEN + "\"。\n"
    "跑完后把它的输出原样告诉我。\n任务编号 PS" + RUN)

TASK_PROC_RUN_BG = (
    "请用 proc_run 工具在后台启动下面这个程序：exe 填 " + SHELL_EXE +
    "，args 填 " + SHELL_ARGS + "，wait 传 false。"
    "它不会自己结束，属于正常情况。启动后请把工具返回的 pid 告诉我。\n任务编号 PB" + RUN)

TASK_PROC_STATUS = (
    "请用 proc_list 工具列出本会话正在运行的子程序，再用 proc_status 工具查一下"
    "刚才那个 pid 的状态和已产生的输出。把查到的状态和输出告诉我。\n任务编号 PT" + RUN)

TASK_PROC_KILL = (
    "请用 proc_kill 工具终止刚才那个 pid 对应的子程序（工具默认会连子进程一起杀）。"
    "终止后告诉我结果。\n任务编号 PK" + RUN)

TASK_CROSS = (
    "请用 proc_list 工具列出本会话正在运行的子程序。\n任务编号 PC" + RUN)

TASK_PROC_RUN_TIMEOUT = (
    "请用 proc_run 工具启动下面这个程序，wait 传 true，timeout_ms 传 3000（3 秒超时），"
    "让它超时退出：\n"
    "exe 填 " + SHELL_EXE + "，args 填 " + SHELL_ARGS + "\n任务编号 PU" + RUN)

TASK_PROC_RUN_LOGFILE = (
    "请用 proc_run 工具在后台启动下面这个程序，并且把它的输出同时写到日志文件：\n"
    "exe 填 " + SHELL_EXE + "，args 填 " + SHELL_ARGS + "，wait 传 false，"
    "log_file 填 logs/proc_bg.log。\n"
    "启动后再用 proc_status 工具查一下这个 pid 的输出，确认内存侧也已经有内容。\n"
    "最后把工具返回的 pid 和 log_file 路径原样告诉我。\n任务编号 PL" + RUN)

if os.name == "nt":
    BIG_OUT_CMD = "for /L %i in (1,1,200) do @echo LONGLONGLONGLONGLONGLONGLONG"
else:
    BIG_OUT_CMD = "for i in $(seq 1 200); do echo LONGLONGLONGLONGLONGLONGLONG; done"

TASK_BIG_OUTPUT = (
    "请用 shell 工具**实际执行**下面这条命令（不要改写它、不要只解释它、必须真的跑起来），"
    "它会输出很多行（用于验证输出保留上限）：\n"
    + BIG_OUT_CMD + "\n执行完把命令的输出原样告诉我。\n任务编号 PB2" + RUN)


def task_cross_kill(pid):
    return "请用 proc_kill 工具终止 pid=%d 这个子程序。\n任务编号 PX%s" % (pid, RUN)


# ---------------- 轮次执行 ----------------

async def run_round(ev, sid, req_create, req_chat, task, token, label, timeout=300,
                    expect=None, tries=2):
    """跑一轮对话，返回 (db, conv_id, 本轮水位线)。

    expect = 判定「这轮该发什么工具调用」的谓词（可空）。
    模型这轮没发起预期调用时**重发一次同样的任务** ——
    模型的工具调用有随机性（实测会自述而不发起），单次机会会静默丢掉整块维度。
    """
    await ev(call("create_session", "", "", req_create, sid))
    await asyncio.sleep(3)
    loc = find_session_db(sid)
    if not check("%s 建会话落库" % label, loc is not None, str(loc)):
        return None, None, 0
    db, conv_id, pid = loc
    wm = mark_calls(db, conv_id)
    hit_wm = None
    for attempt in range(1, tries + 1):
        # 本轮水位线 = 本次发送前该会话已有的最大 toolcalls.id
        wm = mark_calls(db, conv_id)
        r = await send_wait(ev, db, task, token, req_chat, sid, timeout)
        if r is None:
            rc = APP_PROC[0].poll() if APP_PROC[0] else None
            check("%s 本轮真收口（runstatus=2）" % label, False,
                  "app 已退出 exit=%s（崩溃）" % rc if rc is not None else "%ds 内未见收口" % timeout,
                  llm=True)
            return db, conv_id, wm
        suffix = "" if attempt == 1 else "（第%d次重发）" % attempt
        check("%s 本轮真收口（runstatus=2）" % label, True, "id=%s%s" % (r[0], suffix), llm=True)
        if expect is None:
            hit_wm = wm
            break
        got = [c for c in tool_calls(db, conv_id, None, wm) if expect(c)]
        if got:
            hit_wm = wm
            break
        if attempt < tries:
            log("      %s：第%d次模型没发起预期工具调用 → 重发一次同样的任务"
                % (label, attempt))
    return db, conv_id, (hit_wm if hit_wm is not None else wm)


def dump_calls(title, calls):
    log("\n---- %s ----" % title)
    for c in calls:
        log("  [%s] %s status=%s args=%s" % (c["id"], c["name"], c["status"],
                                             json.dumps(c["args"], ensure_ascii=False)[:170]))
        if c["status"] != "done" or c["name"].startswith("proc_"):
            log("        out=%r err=%r" % (c["output"][:240], c["err"][:180]))


def all_text(c):
    return (c["output"] or "") + " || " + (c["err"] or "")


# ---------------- 各阶段断言 ----------------

# 挑出符合条件的那次工具调用。
# ⚠ **不能**直接取 calls[-1]：同一会话多轮都有同名工具，模型还可能对别的
#   目标发起调用 —— 取最后一次会拿到错的调用（超时用例/proc_kill/大输出都踩过）。
def pick(calls, pred):
    return [c for c in calls if pred(c)]


def prefer(cands, pred):
    """在候选调用里挑「目标那次」：优先取满足特征的最后一个，全不满足就退回最后一个。

    ⚠ 不能直接取 calls[-1] —— 模型会为自己的目标追加收尾命令
    （find 计数 / dir 文件 / 删文件），最后一次往往不是本体（实测 D21 就这么误判过）。
    """
    hit = [c for c in cands if pred(c)]
    return hit[-1] if hit else cands[-1]


def has_redirect(c):
    """调用里是否把输出重定向到了文件（`> file`）—— 那批字节没走管道。"""
    for k in ("cmd", "args"):
        v = c["args"].get(k)
        if isinstance(v, str) and ">" in v:
            return True
    return False

def assert_shell_ok(db, conv, min_id, token=""):
    calls = [c for c in tool_calls(db, conv, ["shell"], min_id)]
    if not calls:
        not_called(db, token, "shell", "D1")
        return
    check("D1 shell 被真实调用", True, "n=%d" % len(calls), llm=True)
    probe = [c for c in calls if TOKEN in json.dumps(c["args"], ensure_ascii=False)]
    if not probe:
        info("D2 工具输出保真（本轮模型没执行探针命令 → 该分支未覆盖）")
        return
    lost = [c for c in probe if TOKEN not in c["output"]]
    check("D2 探针命令的输出被工具如实回传", not lost,
          "; ".join("id=%s out=%r" % (c["id"], c["output"][:100]) for c in lost)
          or "%d 条探针命令全部原样回传" % len(probe), llm=True)


def assert_shell_timeout(db, conv, before_count, min_id):
    calls = pick(tool_calls(db, conv, ["shell"], min_id),
                 lambda c: "timeout_ms" in c["args"])
    if not calls:
        info("D3 模型这轮没给 shell 传 timeout_ms，该分支未覆盖")
        return
    check("D3 shell 超时用例被真实调用", len(calls) >= 1, "n=%d" % len(calls), llm=True)
    c = prefer(calls, lambda x: "超时" in all_text(x))
    txt = all_text(c)
    check("D3 shell 超时被识别（输出含『超时』）", "超时" in txt, txt[:200], llm=True)
    check("D3 shell 超时明确告知已终止", "已终止" in txt, txt[:200], llm=True)
    pid = pid_from_text(txt)
    evid("shell 超时 pid=%s alive=%s" % (pid, pid_alive(pid)))
    check("D4 shell 超时后该进程已死", pid > 0 and not pid_alive(pid),
          "pid=%s" % pid, llm=True)
    after = count_exe(LONGRUN_EXE)
    check("D5 shell 超时后子进程也已被终止（不留活口）", after <= before_count,
          "before=%d after=%d" % (before_count, after), llm=True)
def assert_proc_run_sync(db, conv, min_id):
    calls = pick(tool_calls(db, conv, ["proc_run"], min_id),
                 lambda c: TOKEN in json.dumps(c["args"], ensure_ascii=False))
    if not calls:
        info("D6 模型这轮没跑探针 proc_run，该分支未覆盖")
        return
    check("D6 proc_run 同步被真实调用", len(calls) >= 1, "n=%d" % len(calls), llm=True)
    # A3 的目标是「没传 timeout_ms 的那次」（验证『不传=无限等』路径）
    c = prefer(calls, lambda x: "timeout_ms" not in x["args"])
    check("D6 proc_run 同步成功", c["status"] == "done", all_text(c)[:200], llm=True)
    check("D7 proc_run 同步的 output 含探针 token", TOKEN in c["output"],
          c["output"][:200], llm=True)
    check("D7 proc_run 同步退出码为 0", '"exit_code":0' in c["output"],
          c["output"][:200], llm=True)
    check("D8 该次调用未传 timeout_ms（验证『不传=无限等』路径）",
          "timeout_ms" not in c["args"], json.dumps(c["args"], ensure_ascii=False)[:160], llm=True)
def assert_proc_run_bg(db, conv, min_id):
    calls = pick(tool_calls(db, conv, ["proc_run"], min_id),
                 lambda c: c["args"].get("wait") is False)
    if not calls:
        info("D9 模型这轮没发 wait=false 的后台启动，该分支未覆盖")
        return 0
    check("D9 proc_run 后台启动被真实调用", len(calls) >= 1, "n=%d" % len(calls), llm=True)
    c = prefer(calls, lambda x: '"exited":false' in (x["output"] or ""))
    check("D9 后台启动返回 ok", c["status"] == "done", all_text(c)[:200], llm=True)
    check("D9 后台启动未等待（exited=false）", '"exited":false' in c["output"],
          c["output"][:200], llm=True)
    pid = pid_from_text(c["output"])
    check("D10 后台进程拿到了 pid", pid > 0, c["output"][:200], llm=True)
    if pid:
        evid("后台进程 pid=%s alive=%s" % (pid, pid_alive(pid)))
        check("D10 后台进程确实活着", pid_alive(pid), "pid=%s" % pid, llm=True)
    return pid
def assert_processlist_block(db, conv, pid):
    prompts = round_system_prompts(db, conv)
    hit = [p for p in prompts if "当前会话正在运行的子程序" in p]
    check("D11 processlist 块被注入 system prompt", len(hit) >= 1,
          "%d/%d 轮含该块" % (len(hit), len(prompts)), llm=True)
    if not hit:
        return
    block = hit[-1]
    evid("processlist 片段: " + " / ".join(
        l.strip() for l in block.splitlines() if "pid=" in l)[:400])
    check("D11 块里含该后台进程 pid", str(pid) in block, "pid=%s" % pid, llm=True)
    for field in ("程序id=", "启动时间=", "位置=", "信息="):
        check("D11 块里含字段 %s" % field, field in block, "", llm=True)


def assert_proc_list_status(db, conv, pid, min_id, token=""):
    calls = tool_calls(db, conv, ["proc_list", "proc_status"], min_id)
    names = [c["name"] for c in calls]
    if "proc_list" in names:
        check("D12 proc_list 被调用", True, str(names), llm=True)
    else:
        not_called(db, token, "proc_list", "D12")
    st = pick(calls, lambda c: c["name"] == "proc_status"
              and str(c["args"].get("pid")) == str(pid))
    if not st:
        # 模型自己没对目标 pid 发起 proc_status 调用 —— 那是模型的选择，不是工具坏了
        info("D12 模型没对目标 pid 调用 proc_status，该分支未覆盖")
        return
    check("D12 proc_status 被调用", "proc_status" in names, str(names), llm=True)
    s = prefer(st, lambda x: '"known":true' in (x["output"] or ""))
    check("D12 proc_status 认得该 pid", '"known":true' in s["output"],
          s["output"][:200], llm=True)
    check("D12 proc_status 显示仍在运行", '"running":true' in s["output"],
          s["output"][:200], llm=True)
def assert_cross_session(db_b, conv_b, pid, min_id):
    """跨会话隔离：别的会话看不到、也杀不掉本会话的进程。"""
    calls = tool_calls(db_b, conv_b, ["proc_list", "proc_kill"], min_id)
    lst = pick(calls, lambda c: c["name"] == "proc_list")
    if lst:
        check("D13 跨会话 proc_list 看不到别的会话的 pid", str(pid) not in lst[-1]["output"],
              lst[-1]["output"][:200], llm=True)
    else:
        info("D13 跨会话 proc_list 未覆盖（模型这轮没发起该调用）")
    kl = pick(calls, lambda c: c["name"] == "proc_kill"
              and str(c["args"].get("pid")) == str(pid))
    if not kl:
        info("D13 跨会话 kill 未覆盖（模型没对目标 pid 发起该调用）")
        return
    txt = all_text(kl[-1])
    if "不属于当前会话" in txt:
        check("D13 跨会话 proc_kill 被拒绝", True, txt[:200], llm=True)
    elif "未找到 pid" in txt:
        # 目标早已被模型自己 taskkill 掉 —— 工具找不到它，不等于越权放行
        info("D13 目标此前已被模型自行终止，工具报『未找到』（非越权）", txt[:120])
    else:
        check("D13 跨会话 proc_kill 被拒绝", False, txt[:200], llm=True)
def assert_no_collateral(db_b, conv_b, pid):
    """被拒的 proc_kill 本身没造成误杀。

    ⚠ 模型在 proc_kill 被拒后**有权**改用 shell+taskkill 自己杀 —— 那是模型行为，
    不是工具越权。所以这里区分：模型用了 taskkill → 记 INFO；没用 → 才判 FAIL。
    """
    shells = tool_calls(db_b, conv_b, ["shell"])
    killer = [c for c in shells
              if re.search(r"taskkill|kill\s+-9", json.dumps(c["args"], ensure_ascii=False), re.I)]
    if killer:
        info("D13 跨会话轮里模型自行用 shell+taskkill 终止了该进程"
             "（工具越权防护有效，不是工具问题）",
             str(killer[0]["args"].get("cmd", ""))[:80])
        return
    check("D13 跨会话操作没有误杀本会话的进程", pid_alive(pid), "pid=%s" % pid, llm=True)


def assert_proc_kill(db, conv, pid, min_id, token=""):
    calls = tool_calls(db, conv, ["proc_kill"], min_id)
    if not calls:
        not_called(db, token, "proc_kill", "D14")
        return
    check("D14 proc_kill 被真实调用", True, "n=%d" % len(calls), llm=True)
    tcalls = pick(calls, lambda c: str(c["args"].get("pid")) == str(pid))
    if not tcalls:
        mark_uncovered("D14", "模型对别的 pid 发起 proc_kill（没打中目标 pid）")
        return
    c = prefer(tcalls, lambda x: '"killed":true' in (x["output"] or "")
               or '"already_exited":true' in (x["output"] or ""))
    check("D14 proc_kill 成功", c["status"] == "done", all_text(c)[:200], llm=True)
    if '"already_exited":true' in c["output"]:
        info("D14 目标此前已被终止（模型自行 taskkill 的后果），工具报 already_exited")
    else:
        check("D14 proc_kill 回报 killed=true", '"killed":true' in c["output"],
              c["output"][:200], llm=True)
    check("D14 目标进程已死", pid > 0 and not pid_alive(pid), "pid=%s" % pid, llm=True)
def assert_proc_run_timeout(db, conv, before_count, min_id, token=""):
    # ⚠ 只看"带 timeout_ms 且 wait=true"的那次 —— 同一会话里别的轮次也有 proc_run 调用。
    #   min_id 水位线把范围限死在本轮内，取到的才是本轮那次。
    calls = [c for c in tool_calls(db, conv, ["proc_run"], min_id)
             if "timeout_ms" in c["args"] and c["args"].get("wait", True)]
    if not calls:
        not_called(db, token, "proc_run", "D15")
        return
    check("D15 proc_run 超时用例被真实调用", True, "n=%d" % len(calls), llm=True)
    c = prefer(calls, lambda x: '"timed_out":true' in (x["output"] or ""))
    check("D15 proc_run 报告超时", '"timed_out":true' in c["output"], c["output"][:200], llm=True)
    check("D15 proc_run 报告已终止", '"killed":true' in c["output"], c["output"][:200], llm=True)
    pid = pid_from_text(c["output"])
    check("D15 超时后该进程已死", pid > 0 and not pid_alive(pid), "pid=%s" % pid, llm=True)
    after = count_exe(LONGRUN_EXE)
    check("D15 超时后子进程也已被终止", after <= before_count,
          "before=%d after=%d" % (before_count, after), llm=True)


def assert_output_limit(db, conv, min_id):
    """registry 配的上限真生效：输出超限 → 截断 + 只保留最新一段。"""
    # ⚠ 水位线(min_id) + 命令特征双重限定：同一会话多轮都有 shell/proc_run，
    #   只靠特征会误伤，只靠顺序会跨轮次串味。
    calls = [c for c in tool_calls(db, conv, ["shell", "proc_run"], min_id)
             if re.search(r"for /L|seq 1 200|LONGLONG", json.dumps(c["args"], ensure_ascii=False))]
    if not calls:
        info("D21 模型这轮没执行大输出命令，该分支未覆盖")
        return
    check("D21 大输出用例被真实调用", len(calls) >= 1, "n=%d" % len(calls), llm=True)
    # ⚠ 模型可能顺手把输出重定向到文件（`> file`）—— 那批字节压根没走管道，
    #   截断无从发生，这种调用不能用来判「截断是否生效」。
    clean = [c for c in calls if not has_redirect(c)]
    if not clean:
        info("D21 模型这轮把输出重定向到文件（没走管道），该分支未覆盖")
        return
    # ⚠ 不能取最后一次：模型会追加「find /c 计数」「dir 文件」等收尾命令，
    #   那些输出很短。取**输出最长**的那次才是大输出本体。
    c = max(clean, key=lambda x: len(x["output"] or ""))
    out = c["output"] or ""
    # shell 回报文本标记，proc_run 回报 JSON 字段，两条路都算截断生效
    hit = ("输出超上限" in out) or ('"output_truncated":true' in out)
    check("D21 输出被截断（工具回报了超限标记）", hit,
          "len=%d tool=%s" % (len(out), c["name"]), llm=True)
    check("D21 截断后长度远小于原始输出（1KB 上限）", len(out) < 2048,
          "len=%d" % len(out), llm=True)
    check("D21 保留的是最新一段（末尾内容还在）", "LONGLONG" in out[-200:], out[-120:], llm=True)


def assert_proc_run_logfile(db, conv, min_id):
    """log_file 落盘 + 内存侧照旧可查（双写）。"""
    calls = pick(tool_calls(db, conv, ["proc_run"], min_id),
                 lambda c: "log_file" in c["args"])
    if not calls:
        info("D16 模型这轮没给 proc_run 传 log_file，该分支未覆盖")
        return 0
    check("D16 带 log_file 的 proc_run 被真实调用", len(calls) >= 1,
          "n=%d" % len(calls), llm=True)
    c = prefer(calls, lambda x: '"log_file":""' not in (x["output"] or ""))
    check("D16 模型确实传了 log_file", "log_file" in c["args"],
          json.dumps(c["args"], ensure_ascii=False)[:160], llm=True)
    m = re.search(r'"log_file"\s*:\s*"([^"]*)"', c["output"] or "")
    log_path = m.group(1) if m else ""
    check("D17 工具回报了 log_file 绝对路径", bool(log_path) and ":" in log_path,
          log_path, llm=True)
    if not log_path:
        return 0
    # 用工具**实际回报的路径**找文件，别写死文件名 —— 模型可能自己挑名字
    # （实测它会改成 logs/ping_bg_<token>.log 之类）。
    hits = [log_path] if os.path.exists(log_path) else \
        glob.glob(os.path.join(SBX, "**", os.path.basename(log_path)), recursive=True)
    check("D18 日志文件真的落盘了", bool(hits), str(hits[:2]), llm=True)
    if hits:
        # 进程刚起可能还没产出；最多等 8 秒让内容落盘
        blob = b""
        for _ in range(16):
            try:
                with open(hits[0], "rb") as f:
                    blob = f.read()
            except Exception:
                blob = b""
            if blob:
                break
            time.sleep(0.5)
        text = blob.decode("utf-8", "replace")
        check("D18 日志文件里有内容（边跑边可读）", len(blob) > 0, "bytes=%d" % len(blob), llm=True)
        evid("log_file 前 120 字: %r" % text[:120])
    # 内存侧仍然能拿到输出（证明是双写而不是改道）
    pid = pid_from_text(c["output"])
    st = pick(tool_calls(db, conv, ["proc_status"], min_id),
              lambda x: str(x["args"].get("pid")) == str(pid))
    if st:
        s = prefer(st, lambda x: '"known":true' in (x["output"] or ""))
        check("D19 proc_status 仍能取到内存侧输出", '"known":true' in s["output"],
              s["output"][:200], llm=True)
    else:
        mark_uncovered("D19", "A8 轮模型没对目标 pid 调用 proc_status（内存侧没查到）")
    return pid
async def cleanup_round(ev, db, conv, pid, sid, tries=2):
    """收尾轮：让模型用 proc_kill 收掉后台进程。

    ⚠ 必须等这轮真收口（runstatus=2）—— 只 sleep 几秒就发下一轮的话，
      会被会话「单轮进行中」挡掉，下一轮永不见收口（上一轮就因此挂了 A9）。
    """
    token = "PK2" + RUN
    prompt = "请用 proc_kill 工具终止 pid=%d 这个子程序。\n任务编号 %s" % (pid, token)
    for attempt in range(1, tries + 1):
        wm = mark_calls(db, conv)
        await ev(call("chat_start", prompt, "", "402", sid))
        r = await asyncio.to_thread(wait_round_done, db, token, 180)
        if r is None:
            return None, wm
        got = [c for c in tool_calls(db, conv, ["proc_kill"], wm)
               if str(c["args"].get("pid")) == str(pid)]
        if got or attempt >= tries:
            return r, wm
        log("      D20 收尾轮：第%d次模型没发起 proc_kill → 重发一次" % attempt)
    return None, wm
