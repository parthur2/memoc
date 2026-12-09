#!/usr/bin/env python
# check_schema_change.py —— commit 前预检：DB schema（版本号 / 列清单）变了吗？变了有没有用户授权？
# 用法：python test/scripts/check_schema_change.py <commit消息文件>
#   退出码 0 = 放行；1 = 拦住（schema 变了但 commit message 没写明授权）。
import os
import re
import subprocess
import sys

# Windows 控制台 cp936 编码不了部分符号 ⇒ 只把「错误处理」放宽，不改编码本身。
try:
    sys.stdout.reconfigure(errors="replace")
    sys.stderr.reconfigure(errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCHEMA = "src/storage/model/schema/project_schema.h"
# commit message 里出现这些标记 = 这次 schema 变更有用户明确授权。
# 🔴 必须带冒号/完整短语 —— 光出现「授权」两个字会被「无授权标记」这类句子误命中。
MARKERS = ("授权：", "授权:", "用户明确要求", "用户明确授权")


def parse_schema(text):
    """从 project_schema.h 里抽出 (版本号, {(表,列)})。"""
    ver = re.search(r"kProjectSchemaVersion\s*=\s*(\d+)", text)
    cols = set()
    for m in re.finditer(r"CREATE TABLE IF NOT EXISTS\s+(\w+)\s*\((.*?)\n\);", text, re.S):
        table, body = m.group(1), m.group(2)
        for line in body.splitlines():
            line = line.strip()
            if not line or line.startswith("--") or line.startswith("CREATE"):
                continue
            tok = line.split()[0]
            if tok.isidentifier():
                cols.add((table, tok))
    for m in re.finditer(r'\{\s*"(\w+)"\s*,\s*"(\w+)"\s*,', text):
        cols.add((m.group(1), m.group(2)))
    return (int(ver.group(1)) if ver else -1), cols


def git_head_text(path):
    """HEAD 版本的 schema 内容；仓库还没有该文件时返回空串。"""
    try:
        out = subprocess.run(["git", "-C", ROOT, "show", "HEAD:" + path],
                             capture_output=True, text=True, encoding="utf-8", errors="replace")
    except OSError:
        return ""
    return out.stdout if out.returncode == 0 else ""


def read_msg(path):
    if not path or not os.path.isfile(path):
        return ""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def main():
    msg_path = sys.argv[1] if len(sys.argv) > 1 else ""
    full = os.path.join(ROOT, SCHEMA)
    if not os.path.isfile(full):
        print("[FAIL] 找不到 " + SCHEMA)
        return 1
    with open(full, "r", encoding="utf-8", errors="replace") as f:
        work = f.read()
    head_ver, head_cols = parse_schema(git_head_text(SCHEMA))
    work_ver, work_cols = parse_schema(work)
    if head_ver == work_ver and head_cols == work_cols:
        print("[ok] schema 未变（版本 %d / %d 列）" % (work_ver, len(work_cols)))
        return 0

    print("[!!] DB schema 变了（commit 前必须确认是用户授权的）：")
    if head_ver != work_ver:
        print("     schema 版本: %d -> %d" % (head_ver, work_ver))
    for c in sorted(head_cols - work_cols):
        print("     删除列: %s.%s" % c)
    for c in sorted(work_cols - head_cols):
        print("     新增列: %s.%s" % c)

    msg = read_msg(msg_path)
    if any(m in msg for m in MARKERS):
        print("[ok] commit message 已写明授权（%s）" % " / ".join(MARKERS))
        return 0
    print("[FAIL] commit message 没有授权标记 -> 请在消息里写明来源，例：")
    print("      授权：用户明确要求删除 roundlist.prompt_ctx，内容并入 usermsg")
    print("      （没有授权标记 = 这次 schema 变更不在用户需求范围内）")
    return 1


if __name__ == "__main__":
    sys.exit(main())
