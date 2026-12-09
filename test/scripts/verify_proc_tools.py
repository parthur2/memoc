# -*- coding: utf-8 -*-

"""
verify_proc_tools.py —— 新增子程序工具（shell 超时 / proc_run / proc_status / proc_kill /
proc_list）与 processlist 块的真 LLM 多维度行为测试（隔离沙箱）。

要验的问题：
  1. shell 能不能正常跑（输出保真、落库正确）
  2. shell 等待超时**是否真的终止了进程及其子进程**（不留活口）
  3. proc_run 同步 / 后台(wait=false) / 带 timeout 三种模式各自的行为
  4. proc_status / proc_kill / proc_list 是否真能操作进程
  5. processlist 块是否真的按轮注入 system prompt（含 pid/程序id/启动时间/程序位置/信息）
  6. 跨会话隔离：别的会话看不到、也杀不掉本会话的进程

证据来源 = **toolcalls 表的真实落库字节 + roundlist.systemmsg 原文 + 操作系统进程表**，
不是脚本自评。

实现分三层（单文件 30KB 红线）：proc_tools_lib.py（基础设施）/ proc_tools_asserts.py（断言）
/ 本文件（主流程）。

用法：python test/scripts/verify_proc_tools.py   （退出码 = 失败项数）
"""

import asyncio
import subprocess
import sys

from proc_tools_lib import (
    ALL_DIMS,
    APP_OUT,
    APP_PROC,
    COVERED,
    EVID,
    FAILS,
    INFO,
    LONGRUN_EXE,
    NOT_COVERED_WHY,
    RUN,
    SID_A,
    SID_B,
    TOKEN,
    assert_tools_offered,
    check,
    count_exe,
    info,
    kill_sbx,
    launch,
    log,
    make_sandbox,
    mark_calls,
    mark_uncovered,
    pid_alive,
    tool_calls,
)

from proc_tools_asserts import (
    TASK_BIG_OUTPUT,
    TASK_CROSS,
    TASK_PROC_KILL,
    TASK_PROC_RUN_BG,
    TASK_PROC_RUN_LOGFILE,
    TASK_PROC_RUN_SYNC,
    TASK_PROC_RUN_TIMEOUT,
    TASK_PROC_STATUS,
    TASK_SHELL_OK,
    TASK_SHELL_TIMEOUT,
    assert_cross_session,
    assert_no_collateral,
    assert_output_limit,
    assert_proc_kill,
    assert_proc_list_status,
    assert_proc_run_bg,
    assert_proc_run_logfile,
    assert_proc_run_sync,
    assert_proc_run_timeout,
    assert_processlist_block,
    assert_shell_ok,
    assert_shell_timeout,
    cleanup_round,
    dump_calls,
    pick,
    run_round,
    task_cross_kill,
)

# ---------------- 主流程 ----------------

async def main():
    make_sandbox()
    proc, ws, ev = await launch()
    if not ev:
        check("沙箱 app 启动 / CDP 就绪", False, "CDP 未就绪")
        return
    await asyncio.sleep(2)
    try:
        # 会话 A 第 1 轮：shell 正常
        db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_SHELL_OK,
                                          TOKEN, "A1 shell正常",
                                          expect=lambda c: c["name"] == "shell")
        if db_a:
            assert_shell_ok(db_a, conv_a, wm, TOKEN)
        # 工具是否真的被提供给模型 —— 与模型这轮发不发起调用无关
        assert_tools_offered()

        # 会话 A 第 2 轮：shell 超时
        base = count_exe(LONGRUN_EXE)
        db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_SHELL_TIMEOUT,
                                          "ST" + RUN, "A2 shell超时",
                                          expect=lambda c: c["name"] == "shell")
        if db_a:
            assert_shell_timeout(db_a, conv_a, base, wm)

        # 会话 A 第 3 轮：proc_run 同步（不传 timeout_ms）
        db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_PROC_RUN_SYNC,
                                          "PS" + RUN, "A3 proc_run同步",
                                          expect=lambda c: c["name"] == "proc_run")
        if db_a:
            assert_proc_run_sync(db_a, conv_a, wm)

        # 会话 A 第 4 轮：proc_run 后台
        db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_PROC_RUN_BG,
                                          "PB" + RUN, "A4 proc_run后台",
                                          expect=lambda c: c["name"] == "proc_run"
                                          and c["args"].get("wait") is False)
        bg_pid = assert_proc_run_bg(db_a, conv_a, wm) if db_a else 0

        # 会话 A 第 5 轮：proc_list + proc_status（此时后台进程还活着）
        if not bg_pid:
            # A4 没拿到后台 pid → 后续依赖「活着的后台进程」的维度全部无法覆盖，
            # 必须显式登记，不能让「ALL PASS」掩盖覆盖缺口。
            for d in ("D11", "D12", "D13", "D14"):
                mark_uncovered(d, "A4 轮没拿到后台 pid，前置条件不成立")
        if bg_pid:
            db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_PROC_STATUS,
                                              "PT" + RUN, "A5 proc_list+proc_status",
                                              expect=lambda c: c["name"] in
                                              ("proc_list", "proc_status"))
            if db_a:
                assert_proc_list_status(db_a, conv_a, bg_pid, wm, "PT" + RUN)
                assert_processlist_block(db_a, conv_a, bg_pid)

            # 会话 B：跨会话隔离（在 A 的进程还活着时做）
            db_b, conv_b, wm_b1 = await run_round(ev, SID_B, "411", "412", TASK_CROSS,
                                                 "PC" + RUN, "B1 跨会话proc_list",
                                                 expect=lambda c: c["name"] == "proc_list")
            if db_b:
                assert_cross_session(db_b, conv_b, bg_pid, wm_b1)
            db_b, conv_b, wm_b2 = await run_round(ev, SID_B, "411", "412",
                                                 task_cross_kill(bg_pid), "PX" + RUN,
                                                 "B2 跨会话proc_kill",
                                                 expect=lambda c: c["name"] == "proc_kill")
            if db_b:
                assert_cross_session(db_b, conv_b, bg_pid, wm_b2)
                assert_no_collateral(db_b, conv_b, bg_pid)
            # 会话 A 第 6 轮：proc_kill
            db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_PROC_KILL,
                                              "PK" + RUN, "A6 proc_kill",
                                              expect=lambda c: c["name"] == "proc_kill")
            if db_a:
                assert_proc_kill(db_a, conv_a, bg_pid, wm, "PK" + RUN)

        # 会话 A 第 7 轮：proc_run 带 timeout 超时
        base = count_exe(LONGRUN_EXE)
        db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_PROC_RUN_TIMEOUT,
                                          "PU" + RUN, "A7 proc_run超时",
                                          expect=lambda c: c["name"] == "proc_run")
        if db_a:
            assert_proc_run_timeout(db_a, conv_a, base, wm, "PU" + RUN)

        # 会话 A 第 8 轮：proc_run 带 log_file（管道+文件双写）
        db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_PROC_RUN_LOGFILE,
                                          "PL" + RUN, "A8 proc_run带log_file",
                                          expect=lambda c: c["name"] == "proc_run"
                                          and "log_file" in c["args"])
        log_pid = 0
        if db_a:
            log_pid = assert_proc_run_logfile(db_a, conv_a, wm)

        # 会话 A 第 9 轮：大输出 → 验证 registry 配的上限端到端生效
        db_a, conv_a, wm = await run_round(ev, SID_A, "401", "402", TASK_BIG_OUTPUT,
                                          "PB2" + RUN, "A9 大输出截断",
                                          expect=lambda c: c["name"] == "shell")
        if db_a:
            assert_output_limit(db_a, conv_a, wm)

        # 收尾轮（放最后）：杀掉 A8 起的后台进程，不留活口。
        # ⚠ 必须等它真收口 —— 上一轮还没收口就发下一轮会被会话挡掉。
        if log_pid and db_a:
            try:
                r, wm_cl = await cleanup_round(ev, db_a, conv_a, log_pid, SID_A)
            except Exception as e:
                r, wm_cl = None, mark_calls(db_a, conv_a)
                info("D20 收尾轮调用异常（不影响其它断言）", str(e)[:120])
            kills = pick(tool_calls(db_a, conv_a, ["proc_kill"], wm_cl),
                         lambda c: str(c["args"].get("pid")) == str(log_pid))
            if not kills:
                mark_uncovered("D20", "收尾轮模型没对目标 pid 发起 proc_kill")
            elif r is None:
                mark_uncovered("D20", "收尾轮未见收口（模型可能还在处理）")
            else:
                check("D20 log_file 轮的后台进程已被收掉", not pid_alive(log_pid),
                      "pid=%s" % log_pid, llm=True)
        else:
            mark_uncovered("D20", "A8 轮没拿到带 log_file 的后台 pid，无法收尾")

        # 证据汇总
        if db_a:
            dump_calls("会话 A 全部工具调用", tool_calls(db_a, conv_a))
        log("\n---- 证据 %d 条 ----" % len(EVID))
        # 覆盖清单：ALL PASS 不能掩盖覆盖缺口 —— 哪些维度实测了、哪些没覆盖，一眼可见
        hit = [d for d in ALL_DIMS if d in COVERED]
        miss = [d for d in ALL_DIMS if d not in COVERED]
        log("\n---- 覆盖清单 ----")
        log("  实测 %d/%d 项维度：%s" % (len(hit), len(ALL_DIMS), " ".join(hit)))
        if miss:
            log("  未覆盖 %d 项：%s" % (len(miss), " ".join(miss)))
            for d in miss:
                log("     %s —— %s" % (d, NOT_COVERED_WHY.get(d, "模型未发起对应调用")))
    finally:
        # 先按进程树把 app 拉起来的所有子孙收掉（模型可能用 shell 起了自己的后台
        # 进程，工具的槽位表清不到它们）—— rooted 在自己的沙箱 app pid 上，
        # 精准不误伤用户机器上的同名进程。
        try:
            if APP_PROC[0] and APP_PROC[0].poll() is None:
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(APP_PROC[0].pid)],
                               capture_output=True, text=True, timeout=30)
        except Exception:
            pass
        try:
            await ws.close()
        except Exception:
            pass
        if APP_PROC[0]:
            try:
                APP_PROC[0].terminate()
            except Exception:
                pass
        for f in APP_OUT:
            try:
                f.close()
            except Exception:
                pass
        # 收尾：把沙箱路径下还活着的进程全部收掉 —— 跑完不留活口在用户机器上。
        kill_sbx()


if __name__ == "__main__":
    asyncio.run(main())
    log("\n=========== 结果 ===========")
    if FAILS:
        log("FAIL %d 项:" % len(FAILS))
        for f in FAILS:
            log("  - " + f)
    else:
        log("ALL PASS" + ("（%d 条 INFO）" % len(INFO) if INFO else ""))
    sys.exit(len(FAILS))
