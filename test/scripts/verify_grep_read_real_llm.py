# -*- coding: utf-8 -*-
"""verify_grep_read_real_llm.py —— `grep_read` 工具的**真 LLM** 端到端闸门。

🔴 **为什么单独一条闸门**：`grep_read` 是 `grep_search` 结果超限时唯一的取用手段
（回执里会告诉模型「调 grep_read，按 cache_id + offset + limit 分页读回」）。
但它曾经**不在任何角色的 allowed_tools 白名单里** ⇒ 模型根本调不到 ⇒ 是个死工具。

本闸门验的是**真模型**能不能自己走完这条链路：
  ① grep_search 命中超量 ⇒ 结果落缓存、回执给 cache_id；
  ② 模型据此调用 grep_read；
  ③ grep_read 真的读回了缓存内容（含原始命中行）；
  ④ 结果按整行读取（mode=lines）且给出真实 next_offset；
  ⑤ 🔴 缓存正文里的命中数 > 100 ⇒ 模型的 max_matches 真的生效了
     （静默按默认 100 截断 ⇒ 命中数正好 100，是这条链路曾经断掉的根因）。

跑法：python test/scripts/verify_grep_read_real_llm.py
前置：真 LLM 端点可达（凭据从 MemoChat 库读，见 llm_endpoint.py）。
约束：全程跑在临时目录（隔离 storage 根），不碰用户真实工作区。
"""
import glob
import json
import os
import re
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sub_agent_e2e_lib import EXE, Checker, q, round_rows, sys_out  # noqa: E402
import verify_sub_agent_real_llm as R  # noqa: E402

R._load_endpoint()

# 🔴 任务书必须**明确点名**要用的能力（真模型不知道有哪些工具），
#    但不写死调用顺序与参数 —— 那是假 LLM 测试的做法。
# 🔴 **必须逼它取全量**（max_matches=1000）：默认 100 条命中（约 32KB）达不到
#    40KB 上限 ⇒ 不会落缓存 ⇒ 模型拿不到 cache_id ⇒ grep_read 根本没机会被调。
TASK_PROMPT = (
    "请在当前项目目录里完成下面这件事，全程必须用工具自证：\n"
    "1) 先用 grep_search 工具搜索 pattern=needle，参数 include=*.txt、"
    "max_matches=1000（要**全部**命中，不要截断）；\n"
    "2) 如果 grep_search 的结果太大、返回了 cache_id，就**必须**用 grep_read 工具"
    "（参数 cache_id=<短码>、offset=0、limit=40960）把结果读回来；\n"
    "3) 用 file_read 读一下 out_marker.txt，确认里面写着 needle；\n"
    "4) 最后用一段话总结你搜到了多少处命中、在哪个文件、读回了多少内容，"
    "并在正文里用 <resultsummary>…</resultsummary> 包裹这段总结。"
)


def make_case():
    """临时工作区 + 真 LLM 种进 registry + 造超量命中样本。

    🔴 **必须用 R.make_case()**：它负责①建库 ②把真 LLM（base/model/key/ctx）种进
       registry.db ③设工具结果回喂上限。自己造 case 会漏掉②⇒ agent_cli 回落
       默认端点 api.openai.com ⇒ 报「无法连接 api.openai.com:443」（实测踩过）。
    """
    base, proj, storage, reg = R.make_case(prefix="memoc_grepread_")
    # 600 行、每行 ~320 字节 ⇒ 约 190KB ⇒ 必然超过 40KB 上限 ⇒ 落缓存。
    with open(os.path.join(proj, "big.txt"), "w", encoding="utf-8") as f:
        for i in range(600):
            f.write("%d:needle %s\n" % (i, "x" * 300))
    with open(os.path.join(proj, "out_marker.txt"), "w", encoding="utf-8") as f:
        f.write("needle in marker file\n")
    return base, proj, storage


def run_cli(storage, proj, content, timeout=900):
    env = os.environ.copy()
    env["MEMOC_STORAGE_ROOT"] = storage
    env["MEMOC_LOGS_ROOT"] = os.path.join(storage, "logs")
    return R.subprocess.run(
        [EXE, "--storage", storage, "--content", content],
        cwd=proj, env=env, capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=timeout)


def all_tool_calls(pdb):
    """全部轮次里的工具调用明细（含名字与入参）。"""
    out = []
    for row in round_rows(pdb):
        try:
            for tc in json.loads(row["toolcalls"] or "[]"):
                out.append((int(row["subid"]), tc))
        except ValueError:
            continue
    return out


def main():
    c = Checker()
    sys_out("== 探测真 LLM ==")
    probe = R.probe_llm()
    if not probe:
        sys_out("  真 LLM 不可用（%s）⇒ 跳过本闸门" % R.REAL_LLM_BASE)
        return 0
    sys_out("  真 LLM 可用: %s" % probe)
    if not os.environ.get("MEMOC_TEST_LLM_MODEL"):
        R.REAL_LLM_MODEL = probe

    base, proj, storage = make_case()
    try:
        sys_out("== 跑真 LLM ==")
        t0 = time.time()
        res = run_cli(storage, proj, TASK_PROMPT)
        sys_out("  耗时 %ds" % int(time.time() - t0))
        c.check(res.returncode == 0, "G1 CLI 正常退出",
                "rc=%s err=%s" % (res.returncode, (res.stderr or "")[:200]))

        pdb = os.path.join(storage, "1", "1", "project.db")
        if not os.path.exists(pdb):
            c.check(False, "G2 项目库存在", pdb)
            return c.report()
        c.check(True, "G2 项目库存在", pdb)

        calls = all_tool_calls(pdb)
        names = [tc.get("name", "") for _, tc in calls]
        c.check("grep_search" in names, "G3 真 LLM 调用了 grep_search", str(names[:20]))
        c.check("grep_read" in names, "G4 真 LLM 调用了 grep_read（白名单已放开）",
                str(names[:20]))

        # grep_search 的回执里确实给了 cache_id（模型据此才可能调 grep_read）。
        gs_out = ""
        for _, tc in calls:
            if tc.get("name") == "grep_search":
                gs_out = tc.get("output") or ""
                break
        c.check("cache_id=" in gs_out, "G5 grep_search 超限回执给出 cache_id",
                gs_out[:200])

        # grep_read 的回执：读回了内容 + 整行 + 真实 next_offset。
        gr_out = ""
        for _, tc in calls:
            if tc.get("name") == "grep_read":
                gr_out = tc.get("output") or ""
                break
        c.check("needle" in gr_out, "G6 grep_read 读回了原始命中内容", gr_out[:200])
        c.check("[grep_read]" in gr_out and "cache_id=" in gr_out,
                "G7 grep_read 回执头写清 cache_id", gr_out[:160])
        c.check("mode=lines" in gr_out, "G8 grep_read 按整行读取", gr_out[:160])
        c.check("next_offset=" in gr_out, "G9 grep_read 回执给出真实 next_offset",
                gr_out[:160])

        # grep_read 的入参必须带 cache_id（否则说明模型瞎调）。
        gr_in = {}
        for _, tc in calls:
            if tc.get("name") == "grep_read":
                gr_in = tc.get("input") or {}
                break
        c.check(bool(gr_in.get("cache_id")), "G10 grep_read 入参带了 cache_id", str(gr_in))

        # 缓存正文 = grep_search 的**完整**结果（超限时被挪进缓存文件）⇒ 在这里验「参数真生效了」。
        cache_body = ""
        cache_path = ""
        for _, tc in calls:
            if tc.get("name") != "grep_search":
                continue
            out = tc.get("output") or ""
            if "cache_id=" not in out:
                continue
            cid = out.split("cache_id=")[1].split("\n")[0].strip()
            hits = glob.glob(os.path.join(proj, "**", "grep_search", cid + ".txt"), recursive=True)
            if hits:
                cache_path = hits[0]
                with open(cache_path, "r", encoding="utf-8", errors="replace") as f:
                    cache_body = f.read()
            break
        c.check(bool(cache_body), "G11 缓存文件存在且可读", cache_path)
        # 🔴 命中数必须 > 100：模型给的是 max_matches=1000，被静默按默认 100 截断的话就是 100。
        m = re.search(r"匹配 (\d+) 处", cache_body)
        c.check(bool(m) and int(m.group(1)) > 100,
                "G12 max_matches 真生效（命中数 > 100，不是被静默按默认 100 截断）",
                m.group(0) if m else cache_body[:120])
        c.check("[参数提示]" not in cache_body, "G13 没有「参数没生效」的留痕", cache_body[:160])

        return c.report()
    finally:
        if os.environ.get("MEMOC_KEEP_CASE") == "1":
            sys_out("  保留临时目录: %s" % base)
        else:
            shutil.rmtree(base, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
