#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_agent_prompt_block.py —— 角色 yaml 的 prompt 块完整性闸门。

🔴 **为什么单独一条闸门**：`yaml_mini` 解析 `prompt: |-` 块标量时，
正文一旦出现「缩进回退到 0」的行（少写两个空格），块标量**当场结束**——
后面整段 prompt（含 `{tools}` 工具说明、调用格式、`{resultsummary_block}`）
**静默消失**，模型照样能跑，只是永远不知道自己能并行、也永远不知道该写完成标记。
2026-11-03 实测：worker.yaml 第 118 行少了两个空格 ⇒ 10 个子 Agent 的 system
段全部只剩 2474 字符（主 Agent 是 10337），子 Agent 单轮只发 1 个工具、
并反复被判「提前收尾」。

本闸门查四件事（全部**数据驱动**，不抄任何名单）：
  ① 顶层（缩进 0）非空行必须是 `key:` / `- ` / `#` / 文档标记 —— 否则就是缩进丢了；
  ② 按 yaml_mini 的同一规则收集 `prompt` 块，**不得被非结构行截断**；
  ③ 声明了 `allowed_tools` 的角色，其 prompt 块必须含 `{tools}`（否则模型看不到工具说明）；
  ④ prompt 块里的 `{xxx}` 必须是 prompt.cpp 真的认识的占位符（防写错名字被渲染成空）；
  ⑤ `allowed_tools` 里有能起子进程的工具（`proc_run` / `shell`）的角色，其 prompt 块必须含
     `{processlist_block}`（否则模型永远看不到「自己起的程序还在跑」⇒ 重复启动 / 进程泄漏）。

跑法：python test/scripts/verify_agent_prompt_block.py
退出码：0 = 全过；1 = 有违规。
"""
import os
import re
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
AGENT_DIR = os.path.join(ROOT, "src", ".memoc", "agent")
PROMPT_CPP = os.path.join(ROOT, "src", "agent", "infra", "prompt", "prompt.cpp")

BLOCK_START = re.compile(r"^prompt:\s*[|>]")
PLACEHOLDER = re.compile(r"\{([A-Za-z_][A-Za-z0-9_]*)\}")
RESOLVER_KEY = re.compile(r'key\s*==\s*"([A-Za-z_][A-Za-z0-9_]*)"')
DOC_MARKERS = ("---", "...")
# 能起子进程的工具：白名单里有它们 ⇒ 模型会自己起进程 ⇒ prompt 必须能看到运行中清单。
PROC_SPAWNERS = ("proc_run", "shell")


def read_text(path):
    """读文本并去掉行尾 \\r（仓库 core.autocrlf=true，工作区是 CRLF）。"""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return [ln.rstrip("\n").rstrip("\r") for ln in f]


def indent_of(line):
    """该行的前导空格数。"""
    return len(line) - len(line.lstrip(" "))


def is_structure_line(content):
    """该行是否算 yaml 结构行（key: / 列表项 / 注释 / 文档标记）。

    参数：content = 已去缩进的行文本。返回：True = 结构行。
    """
    if not content or content.startswith("#") or content.startswith("-"):
        return True
    if content in DOC_MARKERS:
        return True
    colon = content.find(":")
    if colon <= 0:
        return False
    if colon + 1 >= len(content):
        return True
    return content[colon + 1] in " \t"


def top_level_violations(lines):
    """列 0 的非法行：既不是 key: 也不是列表项/注释/文档标记。返回 [(行号, 行文本)]。"""
    bad = []
    for i, line in enumerate(lines, 1):
        if not line.strip() or indent_of(line) != 0:
            continue
        if not is_structure_line(line):
            bad.append((i, line))
    return bad


def collect_prompt_block(lines):
    """按 yaml_mini 规则收集 prompt 块正文。返回 (正文, 起始行号, 截断行号或 None)。

    参数：lines = 文件行列表。块在「非空行缩进 <= 0」处结束，与父键缩进 0 一致。
    """
    start = None
    for i, line in enumerate(lines):
        if BLOCK_START.match(line):
            start = i
            break
    if start is None:
        return None, None, None
    body, broken = [], None
    for j in range(start + 1, len(lines)):
        line = lines[j]
        if not line.strip():
            body.append("")
            continue
        if indent_of(line) == 0:
            if not is_structure_line(line):
                broken = j + 1
            break
        body.append(line)
    return "\n".join(body), start + 1, broken


def resolver_keys():
    """prompt.cpp 里 resolveKey 真正认识的占位符名（真源，不抄清单）。"""
    if not os.path.exists(PROMPT_CPP):
        return set()
    return set(RESOLVER_KEY.findall("\n".join(read_text(PROMPT_CPP))))


def parse_allowed_tools(lines):
    """收集 allowed_tools 段声明的工具名。参数：lines = 文件行列表。返回：工具名列表。"""
    names, inside = [], False
    for line in lines:
        stripped = line.strip()
        if stripped == "allowed_tools:":
            inside = True
            continue
        if not inside or not stripped or stripped.startswith("#"):
            continue
        if stripped.startswith("- "):
            names.append(stripped[2:].strip())
            continue
        break
    return names


def check_file(path, known_keys):
    """检查单个角色 yaml。返回 (失败项列表, 通过项列表)。"""
    lines = read_text(path)
    name = os.path.basename(path)
    fails, passes = [], []

    for lineno, text in top_level_violations(lines):
        fails.append("%s 第 %d 行顶格但不是 key:/列表项 ⇒ 缩进丢了，会截断上方块标量：%s"
                     % (name, lineno, text[:60]))
    if not fails:
        passes.append("%s 顶层缩进结构合法" % name)

    body, start_line, broken = collect_prompt_block(lines)
    if start_line is None:
        fails.append("%s 没有 prompt 块（角色 yaml 必须有）" % name)
        return fails, passes
    if broken:
        fails.append("%s 的 prompt 块被第 %d 行截断（该行顶格但不是结构行）⇒ 后半段没到达模型"
                     % (name, broken))
    else:
        passes.append("%s prompt 块在第 %d 行开始且完整结束" % (name, start_line))

    has_tools_decl = any(line.strip() == "allowed_tools:" for line in lines)
    if has_tools_decl and "{tools}" not in body:
        fails.append("%s 声明了 allowed_tools，但 prompt 块里没有 {tools}"
                     " ⇒ 模型看不到任何工具说明" % name)
    elif has_tools_decl:
        passes.append("%s 声明了 allowed_tools 且 prompt 含 {tools}" % name)

    if has_tools_decl:
        unknown = sorted(set(PLACEHOLDER.findall(body)) - known_keys)
        if unknown:
            fails.append("%s prompt 里的占位符 prompt.cpp 不认识：%s ⇒ 会被渲染成空"
                          % (name, "、".join("{%s}" % u for u in unknown)))
        else:
            passes.append("%s prompt 占位符全部被 prompt.cpp 支持" % name)

    spawners = [t for t in parse_allowed_tools(lines) if t in PROC_SPAWNERS]
    if spawners and "{processlist_block}" not in body:
        fails.append("%s 的 allowed_tools 含 %s（能起子进程），但 prompt 块里没有 {processlist_block}"
                     " ⇒ 模型永远看不到自己起的程序还在跑，会重复启动 / 留野进程"
                     % (name, "/".join(spawners)))
    elif spawners:
        passes.append("%s 能起子进程且 prompt 含 {processlist_block}" % name)
    return fails, passes


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--agent-dir", default=AGENT_DIR, help="角色 yaml 目录（默认 src/.memoc/agent）")
    args = ap.parse_args()
    agent_dir = args.agent_dir
    known = resolver_keys()
    if not known:
        print("FAIL 读不到 prompt.cpp 的占位符清单 ⇒ 无法核对（路径 %s）" % PROMPT_CPP)
        return 1
    names = sorted(n for n in os.listdir(agent_dir) if n.endswith(".yaml"))
    if not names:
        print("FAIL %s 下没有角色 yaml" % agent_dir)
        return 1
    fails, passes = [], []
    for name in names:
        f, p = check_file(os.path.join(agent_dir, name), known)
        fails.extend(f)
        passes.extend(p)
    for line in passes:
        print("PASS %s" % line)
    for line in fails:
        print("FAIL %s" % line)
    if fails:
        print("\n%d 项失败（角色 yaml 的 prompt 完整性）" % len(fails))
        return 1
    print("\nALL PASS：%d 个角色 yaml 的 prompt 块完整、占位符全被支持" % len(names))
    return 0


if __name__ == "__main__":
    sys.exit(main())
