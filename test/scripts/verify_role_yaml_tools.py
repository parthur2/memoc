#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_role_yaml_tools.py —— 角色 yaml 的 allowed_tools 白名单闸门。

🔴 **为什么单独一条闸门**：`yaml_mini` 解析列表时**对缩进敏感**——
列表项少两个空格（顶格 `- x`）⇒ 解析器当场**截断**这个列表，
后面的工具（web_search / file_delete / …）**静默消失**，模型根本调不到，
而**没有任何报错**（2026-10-31 实测：模型只看到前半段工具，于是用 file_write
代替 file_move、把该删的文件留着不删 ⇒ 真 LLM 闸门整片红）。

本闸门查三件事：
  ① 列表项的缩进**必须**与同列表其它项一致（顶格 ⇒ 直接报错并指出行号）；
  ② 每个工具名**必须**是已注册的工具（拼错 ⇒ 报错）；
  ③ 每个角色的工具数**必须**与期望一致（少一个就说明列表被截断了）。

🔴 **工具名单不抄一份写死的清单**：内置工具名单直接**问编译产物**要
（`tool_list_selftest` 打印注册表真名单）—— 抄一份清单必然腐坏：
新增工具时忘了改这里 ⇒ 闸门集体假红（2026-11-03 加 computer_* 时真踩过）。
产品层工具（子 Agent 调度）不在 builtin 注册表里，是产品层契约，仍显式列出。

跑法：python test/scripts/verify_role_yaml_tools.py
"""
import os
import subprocess
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
AGENT_DIR = os.path.join(ROOT, "src", ".memoc", "agent")
LIST_NAMES = ("tool_list_selftest.exe", "tool_list_selftest")

# 产品层工具（子 Agent 调度）：不在 builtin 注册表里，是产品层自己的契约。
PRODUCT_TOOLS = {
    "agent_invoke", "agent_spawn", "agent_wait", "agent_resume", "agent_cancel",
    "agent_list", "agent_result", "agent_history",
    "conv_list", "conv_messages", "conv_roundlist",
}

# MCP 工具（mcp_server.exe 启动后按会话注入）：允许出现在白名单里，但不计入内置工具数。
MCP_TOOLS = {"list_directory", "read_file"}


def find_list_selftest():
    """找（或现编）tool_list_selftest —— 它打印注册表里的真工具名单。"""
    rel = os.path.join(ROOT, "build", "release")
    for base in (rel, os.path.join(ROOT, "build", "debug")):
        if not os.path.isdir(base):
            continue
        for dirpath, _dirs, files in os.walk(base):
            for n in LIST_NAMES:
                if n in files:
                    return os.path.join(dirpath, n)
    build_dir = os.path.join(rel, "cmake")
    if not os.path.isdir(build_dir):
        return None
    try:
        subprocess.run(["cmake", "--build", build_dir, "--config", "Release",
                        "--target", "tool_list_selftest"],
                       capture_output=True, timeout=900)
    except Exception as exc:
        print("FAIL 编 tool_list_selftest 失败：%s" % exc)
        return None
    for dirpath, _dirs, files in os.walk(rel):
        for n in LIST_NAMES:
            if n in files:
                return os.path.join(dirpath, n)
    return None


def builtin_tool_names():
    """内置工具真名单（问编译产物要，不抄源码）。拿不到返回 None。"""
    exe = find_list_selftest()
    if not exe:
        return None
    try:
        out = subprocess.run([exe], capture_output=True, timeout=60)
    except Exception as exc:
        print("FAIL 跑 tool_list_selftest 失败：%s" % exc)
        return None
    names = set()
    for line in out.stdout.decode("utf-8", "replace").splitlines():
        line = line.strip()
        if not line:
            continue
        names.add(line.split("\t")[0].strip())
    return names or None


def parse_allowed_tools(path, known):
    """返回 (工具名列表, 错误列表)。错误 = 缩进不一致 / 名字不认识。"""
    tools, errors = [], []
    in_list = False
    indent_ref = None
    with open(path, "r", encoding="utf-8") as f:
        for lineno, line in enumerate(f, 1):
            raw = line.rstrip("\n").rstrip("\r")
            if not in_list:
                if raw.strip() == "allowed_tools:":
                    in_list = True
                continue
            stripped = raw.strip()
            if not stripped or stripped.startswith("#"):
                continue
            if not stripped.startswith("-"):
                break  # 列表结束
            item = stripped[1:].strip()
            indent = len(raw) - len(raw.lstrip(" "))
            if indent_ref is None:
                indent_ref = indent
            elif indent != indent_ref:
                errors.append("第 %d 行缩进 %d（应为 %d）：%s" % (lineno, indent, indent_ref, raw))
                continue
            if item not in known and item not in MCP_TOOLS:
                errors.append("第 %d 行工具名不认识：%s" % (lineno, item))
                continue
            if item in known:
                tools.append(item)
    return tools, errors


def main():
    builtin = builtin_tool_names()
    if not builtin:
        print("FAIL 拿不到内置工具真名单（tool_list_selftest 没编出来）⇒ 无法核对白名单")
        return 1
    known = set(builtin) | PRODUCT_TOOLS
    # 每个角色的期望工具数：scheduler = 全部内置 + 全部产品层；worker = 全部内置（子 Agent 不带 agent_*）。
    expect = {
        "scheduler.yaml": len(builtin) + len(PRODUCT_TOOLS),
        "worker.yaml": len(builtin),
    }
    failures = []
    for name, expect_n in expect.items():
        path = os.path.join(AGENT_DIR, name)
        if not os.path.exists(path):
            print("FAIL %s 不存在：%s" % (name, path))
            failures.append(name)
            continue
        tools, errors = parse_allowed_tools(path, known)
        for e in errors:
            print("FAIL %s %s" % (name, e))
            failures.append(name)
        if len(tools) != expect_n:
            print("FAIL %s 工具数 %d（期望 %d）：%s" % (name, len(tools), expect_n, " ".join(tools)))
            failures.append(name)
        else:
            print("PASS %s 工具数 %d，缩进与名字都对" % (name, len(tools)))
    if failures:
        print("FAIL 明细：%s" % "、".join(sorted(set(failures))))
        return 1
    print("ALL PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
