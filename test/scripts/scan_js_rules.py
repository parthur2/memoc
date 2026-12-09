#!/usr/bin/env python3
"""scan_js_rules.py —— AGENTS.md「三·代码规则」在前端 JS/TS 上的机器闸门。

为什么要有这个闸门：scan_cpp_rules.py 只管自研 C++（src/ + test/scripts），
webui/ 下的前端代码从来没有被「三·代码规则」机器管过 ⇒ 文件头写十行、函数上方
写十行注释、函数体内挂行内注释都没人拦 ⇒ 规则事实上只对一半代码生效。

本脚本只报「结构可判定」的硬违规，口径与 scan_cpp_rules.py 严格对齐：
  R1 文件头说明 ≤ 3 行          （AGENTS.md 三·3.1）
  R2 函数注释 ≤ 3 行            （AGENTS.md 三·3.1）
  R4 函数体内禁止出现行内注释     （AGENTS.md 三·3.1「函数行内禁止写一切注释」）

R3（函数体 ≤ 50 行）由 scan_func_len.py 统一负责（它的口径是「函数总跨度」，
比本脚本的「函数体」更严）⇒ 本脚本不重复报 R3。

刻意**不**判的：与 C++ 侧同款 ——「有传值的参数说明」只能靠 code review，
强判形参名会把注释变成参数表，与「注释 ≤ 3 行」自相矛盾。

识别实现**复用** scan_func_len.py 的 mask_js / find_body_brace / brace_scan
⇒ 与函数长度闸门同一套算法 ⇒ 不会两套口径打架。

跑法：python test/scripts/scan_js_rules.py [--max-report N]
退出码：0 = 全过；1 = 有违规。
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.stdout.reconfigure(encoding="utf-8", errors="replace")

import scan_func_len as F

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WEBUI = os.path.join(ROOT, "webui")

JS_EXT = (".js", ".jsx", ".mjs", ".ts", ".tsx")

# 产物 / 备份 / 依赖：不是源码，不归本规则管
SKIP_DIRS = {"node_modules", "dist", "tmp", "_backup", "build", ".git", ".cache",
             "coverage", ".vite"}


def js_comment_mask(text):
    """返回与 text **等长**的掩码：只保留注释，代码/字符串/正则/模板串全部清空。

    为什么需要它：R4 判的是「代码行尾挂着 // 注释」，而字符串里的 "//"（如 URL）
    不是注释 ⇒ 必须先把字符串挖空再找 //。
    与 mask_js 是互补的一对：mask_js 留代码、挖注释；本函数留注释、挖代码。

    ⚠ 必须与原文**等长**：本掩码要和 mask_js 按**同一列号**配对使用
    （R4 = 代码掩码行尾有 // 且 注释掩码同位置有内容）。
    早先的实现用 out.append 累积、并在每个注释段前多插 1 个空格
    ⇒ 掩码比原文长 N 个字符 ⇒ 之后所有列号全部错位 ⇒ 掩码互补性失效
    ⇒ R4 判定不可信（既可能假绿也可能假红）。
    现在改为「先铺满空格、再把注释原地填回」⇒ 长度恒等于原文。
    """
    n = len(text)
    out = ["\n" if ch == "\n" else " " for ch in text]
    i = 0
    while i < n:
        if text.startswith("//", i):
            while i < n and text[i] != "\n":
                out[i] = text[i]
                i += 1
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            if j < 0:
                j = n - 2
            # 保留块注释正文（供 R1/R2 数行），但把块注释内部的 "//" 挖成空格 ——
            # 否则 `/* 见 http://x */` 这种尾随块注释会被 R4 误判成「代码行尾挂 // 注释」。
            # 原地替换 ⇒ 长度不变；接缝处也不会冒出 "//"。
            k = i
            while k < j + 2:
                if text[k] == "\n":
                    out[k] = "\n"
                elif text.startswith("//", k):
                    out[k] = " "
                    out[k + 1] = " "
                    k += 1
                else:
                    out[k] = text[k]
                k += 1
            i = j + 2
            continue
        if text[i] == "/":
            end = F._regex_end(text, i)
            if end > 0:
                i = end + 1
                continue
        if text[i] in "\"'`":
            q = text[i]
            i += 1
            while i < n:
                if text[i] == "\\":
                    i += 2
                    continue
                if text[i] == q:
                    i += 1
                    break
                i += 1
            continue
        i += 1
    return "".join(out)
def is_pure_comment(code_line, comment_line):
    """该行是不是「整行都是注释」（独立注释行，不算行内注释）。"""
    return code_line.strip() == "" and comment_line.strip() != ""


def comment_block_before(lines, code_lines, idx):
    """紧邻第 idx 行之前的连续纯注释行区间 [start, end]（0 基，含端点）；无则 None。

    与 scan_cpp_rules.comment_block_before 同口径、同修正：
    必须返回**不倒置**的区间。早先的实现返回 (b, a-1)，当注释块顶到文件开头时
    a=0 ⇒ 第二个端点算成 -1 ⇒ 切片 lines[b:0] 为空 ⇒ 注释行数恒算成 1
    ⇒ 函数头注释超长的违规被整块漏报（闸门恒绿）。
    """
    end = idx - 1
    while end >= 0 and lines[end].strip() == "":
        end -= 1
    if end < 0 or not is_pure_comment(code_lines[end], lines[end]):
        return None
    start = end
    while start - 1 >= 0 and is_pure_comment(code_lines[start - 1], lines[start - 1]):
        start -= 1
    return (start, end)


def count_comment_lines(lines, a, b):
    """注释块折算成「行数」：// 每行算 1；/* */ 按内容行数算（至少 1）。

    与 scan_cpp_rules.count_comment_lines 同口径、同修正：
    必须用 "\\n".join 而不是 "".join —— 用 "".join 会把整个注释块拼成**一行**
    ⇒ split("\\n") 只得到 1 段 ⇒ 行数恒为 1 ⇒ **R2 永远检不出违规**（闸门恒绿）。
    """
    if b < a:
        return 0
    text = "\n".join(lines[a:b + 1])
    cnt = 0
    for seg in text.split("\n"):
        s = seg.strip()
        if not s:
            continue
        if s.startswith("*") or s.startswith("/*") or s.endswith("*/"):
            inner = s.strip("*").strip("/").strip()
            if inner:
                cnt += 1
            continue
        cnt += 1
    return max(cnt, 1)


def scan_file(path):
    """扫描单个 JS/TS 文件，返回 [(rule, line, msg)]。"""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    raw_lines = text.split("\n")
    code_lines = F.mask_js(text).split("\n")
    cmt_lines = js_comment_mask(text).split("\n")
    issues = []

    # ---- R1 文件头说明 ≤ 3 行 ----
    head_end = 0
    for idx, line in enumerate(raw_lines):
        if line.strip() == "":
            continue
        if is_pure_comment(code_lines[idx], cmt_lines[idx]):
            head_end = idx + 1
            continue
        break
    if head_end > 3:
        issues.append(("R1", head_end, "文件头说明 %d 行 > 3 行" % head_end))

    for fn in F.scan_js_ranges(path):
        sig = fn["sig_line"]
        body = fn["body_line"]
        end = fn["end_line"]
        name = fn["name"]
        # ---- R2 函数注释 ≤ 3 行 ----
        blk = comment_block_before(raw_lines, code_lines, sig)
        if blk:
            cnt = count_comment_lines(raw_lines, blk[0], blk[1])
            if cnt > 3:
                issues.append(("R2", blk[0] + 1,
                               "函数 %s 注释 %d 行 > 3" % (name, cnt)))
    # ---- R4 函数体内禁止行内注释 ----
    # 判据：代码行的行尾挂着 // 注释。整行都是注释的**不算**「行内注释」
    # （与 scan_cpp_rules 同口径：独立注释行允许，行尾注释不允许）。
    # 按**行号**去重：嵌套函数的内层与外层函数体都覆盖那一行 ⇒ 只报一次。
    r4_lines = set()
    for fn in F.scan_js_ranges(path):
        for idx in range(fn["body_line"], fn["end_line"] + 1):
            if is_pure_comment(code_lines[idx], cmt_lines[idx]):
                continue
            if "//" in cmt_lines[idx]:
                # 不 break：同一函数里的**每一处**行内注释都要报。
                # break 会让「每函数只报第一处」⇒ 闸门读数低于真实值（假绿）。
                r4_lines.add(idx)
    for idx in sorted(r4_lines):
        issues.append(("R4", idx + 1, "第 %d 行有行内注释" % (idx + 1)))
    return issues


def collect_files():
    """收集要扫的 JS/TS 文件：webui/src、webui/e2e、webui 根目录。"""
    files = []
    seen = set()

    def add(path):
        if path in seen:
            return
        seen.add(path)
        files.append(path)

    for base in ("src", "e2e"):
        root = os.path.join(WEBUI, base)
        if not os.path.isdir(root):
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
            for fn in sorted(filenames):
                if fn.endswith(JS_EXT):
                    add(os.path.join(dirpath, fn))
    for fn in sorted(os.listdir(WEBUI)):
        full = os.path.join(WEBUI, fn)
        if os.path.isfile(full) and fn.endswith(JS_EXT):
            add(full)
    files.sort()
    return files


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max-report", type=int, default=200)
    args = ap.parse_args()

    files = collect_files()
    total = 0
    by_rule = {}
    reported = 0
    for path in files:
        found = scan_file(path)
        if not found:
            continue
        rel = os.path.relpath(path, ROOT)
        for rule, line, msg in found:
            total += 1
            by_rule[rule] = by_rule.get(rule, 0) + 1
            if reported < args.max_report:
                print("  [%s] %s:%d  %s" % (rule, rel, line, msg))
                reported += 1
    print("---- 扫过 %d 个 JS/TS 文件，违规 %d 处 ----" % (len(files), total))
    for rule in sorted(by_rule):
        print("  %s: %d" % (rule, by_rule[rule]))
    if total:
        print("FAIL  存在 AGENTS.md 三·代码规则违规（前端）")
        return 1
    print("ALL PASS：文件头/函数注释/行内注释 全部合规")
    return 0


if __name__ == "__main__":
    sys.exit(main())
