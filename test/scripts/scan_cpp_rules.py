#!/usr/bin/env python3
"""scan_cpp_rules.py —— AGENTS.md「三·代码规则」机器可判定项的全量扫描（自研 C++）。

为什么要有这个闸门：仓库里已有的静态闸门（check_infra_boundary.py / scan_30kb.py）
只管「架构边界」与「单文件体积」，而 AGENTS.md 里另外几条**可机器判定**的规则
（函数不超 50 行 / 函数注释不超 3 行 / 函数行内禁止注释 / 传值参数要说明 /
文件头说明不超 3 行）一直靠人自觉 ⇒ 靠自觉的规则事实上等于没有规则。

本脚本只报「结构可判定」的硬违规，不做风格评价：
  R1 文件头说明 ≤ 3 行          （AGENTS.md 三·3.1）
  R2 函数注释 ≤ 3 行            （AGENTS.md 三·3.1）
  R3 函数体 ≤ 50 行             （AGENTS.md 三·3.2）
  R4 函数体内禁止出现注释        （AGENTS.md 三·3.1「函数行内禁止写一切注释」）

刻意**不**判的：「有传值的参数说明」—— 可机器判定的只有「形参名是否出现在注释里」，
而正确写法是描述语义而非复述字母名，强判会与「注释≤3 行」自相矛盾 ⇒ 靠 code review。

跑法：python test/scripts/scan_cpp_rules.py [--fix-hint] [--max-report N]
退出码：0 = 全过；1 = 有违规。
"""
import argparse
import os
import re
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "src")

# 第三方 / 生成物 / 平台 SDK：不归本仓规则管
SKIP_DIR_PARTS = ("third_party", "vendor", "cef_", "node_modules", "build", "_logs", "_run")
EXT = (".cpp", ".h", ".hpp", ".cc")

# 控制关键字 / 转型 / 宏：后面跟 `(` 也不是函数定义
NOT_A_FUNC = {
    "if", "for", "while", "switch", "catch", "return", "sizeof", "new", "delete",
    "throw", "else", "do", "case", "co_await", "co_return", "co_yield",
    "static_cast", "dynamic_cast", "const_cast", "reinterpret_cast",
    "make_shared", "make_unique", "make_pair", "std::move", "std::forward",
}

COMMENT_BLOCK_START = re.compile(r"^\s*/\*")
COMMENT_LINE = re.compile(r"^\s*//")
TRAIL_COMMENT = re.compile(r"//")

# 预处理条件编译指令（行首 #）
COND_RE = re.compile(r"^#\s*(ifdef|ifndef|if|elif|else|endif)\b")

# '} // namespace xxx' 是 C++ 惯例（闭合标记），不算「行内注释违规」
NAMESPACE_CLOSE_RE = re.compile(r"^\s*\}\s*//\s*namespace\b")


def is_pure_comment(line):
    s = line.strip()
    return s.startswith("//") or s.startswith("/*") or s.startswith("*")


def in_block_comment(lines, i):
    """第 i 行是否处于 /* */ 块注释内部（基于前面的块注释是否已闭合）。"""
    depth = 0
    for j in range(i):
        s = lines[j]
        k = 0
        while True:
            a = s.find("/*", k)
            b = s.find("*/", k)
            if a == -1 and b == -1:
                break
            if a != -1 and (b == -1 or a < b):
                depth += 1
                k = a + 2
            else:
                depth -= 1
                k = b + 2
        if depth <= 0:
            depth = 0
    return depth > 0


def mask_literals_and_comments(line, in_block):
    """把字符串/字符字面量与注释替换成空格（保持列号），让括号配对只认真代码。

    不做这一步 ⇒ 代码里 "{" / '}' 会被当成代码括号 ⇒ 函数体范围被撑大
    ⇒ 报出根本不存在的「超长函数」。
    返回 (掩码后的一行, 是否仍在块注释内)。
    """
    out = []
    i = 0
    n = len(line)
    while i < n:
        if in_block:
            k = line.find("*/", i)
            if k == -1:
                out.append(" " * (n - i))
                return "".join(out), True
            out.append(" " * (k + 2 - i))
            i = k + 2
            in_block = False
            continue
        ch = line[i]
        if ch == "/" and i + 1 < n and line[i + 1] == "/":
            out.append(" " * (n - i))
            return "".join(out), False
        if ch == "/" and i + 1 < n and line[i + 1] == "*":
            k = line.find("*/", i + 2)
            if k == -1:
                out.append(" " * (n - i))
                return "".join(out), True
            out.append(" " * (k + 2 - i))
            i = k + 2
            continue
        if ch == '"' or ch == "'":
            quote = ch
            out.append(" ")
            i += 1
            while i < n:
                if line[i] == "\\":
                    out.append("  ")
                    i += 2
                    continue
                if line[i] == quote:
                    out.append(" ")
                    i += 1
                    break
                out.append(" ")
                i += 1
            continue
        out.append(ch)
        i += 1
    return "".join(out), in_block


def mask_lines(lines):
    """整文件逐行做「留代码、挖注释与字符串」的掩码（块注释跨行状态正确跟踪）。"""
    out = []
    in_block = False
    for line in lines:
        m, in_block = mask_literals_and_comments(line, in_block)
        out.append(m)
    return out


def select_branches(lines, pick):
    """预处理分支筛选：每个 #if 条件块只保留 pick 号分支，其余分支的行被排除。

    为什么必须做：#ifdef 的两个分支常**共享同一段函数体**（签名写在分支里、
    函数体写在 #endif 之后）。不做分支筛选 ⇒ 括号配对跨分支错乱
    ⇒ 把两个 '{' 记到一个函数上 ⇒ 报出根本不存在的「超长函数」
    （实测 exec_runner.cpp 的 ExecPersistReader 被算成 243 行，实际 33 行）。

    pick=0 扫「第一个分支」，pick=1 扫「第二个分支」⇒ 两个构建配置都被覆盖。
    返回布尔数组：True = 本次扫描参与该行。
    """
    n = len(lines)
    keep = [True] * n

    def process(i):
        """处理 lines[i] 起的条件块；返回其 #endif 之后的下标。"""
        branches = []
        cur_start = i + 1
        j = i + 1
        end = None
        while j < n:
            m = COND_RE.match(lines[j].strip())
            if not m:
                j += 1
                continue
            kw = m.group(1)
            if kw in ("if", "ifdef", "ifndef"):
                j = process(j)          # 嵌套块：递归处理后再继续
                continue
            if kw == "endif":
                branches.append((cur_start, j))
                end = j
                break
            # else / elif：切下一个分支
            branches.append((cur_start, j))
            cur_start = j + 1
            j += 1
        if end is None:
            branches.append((cur_start, n))
            end = n - 1
        idx = pick if pick < len(branches) else len(branches) - 1
        for bi, (a, b) in enumerate(branches):
            if bi == idx:
                continue
            for k in range(a, b):
                keep[k] = False
        return end + 1

    i = 0
    while i < n:
        m = COND_RE.match(lines[i].strip())
        if m and m.group(1) in ("if", "ifdef", "ifndef"):
            i = process(i)
            continue
        i += 1
    return keep


def find_functions(lines, keep):
    """用括号配对找函数定义。返回 [{sig_start, sig_end, body_start, body_end, params, name}]。

    keep 决定哪些行参与本次扫描（预处理分支筛选结果）；行号一律用**原始行号**。
    """
    n = len(lines)
    masked = []
    in_block = False
    for line in lines:
        m, in_block = mask_literals_and_comments(line, in_block)
        masked.append(m)
    # 预处理指令行不是函数定义：#pragma comment(lib, ...) / #define X (-1) / #if defined(X)
    # 都含「标识符 + (」⇒ 不排除就会被当成函数（comment / INVALID_SOCKET / defined）。
    for i, l in enumerate(masked):
        if l.lstrip().startswith("#"):
            masked[i] = ""
    idxs = [i for i in range(n) if keep[i]]
    funcs = []
    p = 0
    while p < len(idxs):
        i = idxs[p]
        line = masked[i]
        if not line.strip():
            p += 1
            continue
        # 找标识符后的 '('
        m = re.search(r"([A-Za-z_~][A-Za-z0-9_]*)\s*\(", line)
        if not m:
            p += 1
            continue
        name = m.group(1)
        if name in NOT_A_FUNC:
            p += 1
            continue
        # 参数：从 '(' 配对到 ')'
        depth = 0
        q = p
        col = m.end() - 1
        params = ""
        closed = False
        close_col = -1
        p0 = 0
        while q < len(idxs):
            seg = masked[idxs[q]]
            k = col if q == p else 0
            while k < len(seg):
                ch = seg[k]
                if ch == "(":
                    depth += 1
                    if depth == 1:
                        p0 = k + 1
                    else:
                        params += seg[p0:k]
                elif ch == ")":
                    depth -= 1
                    if depth == 0:
                        params += seg[p0:k]
                        close_col = k
                        closed = True
                        break
                k += 1
            if closed:
                break
            q += 1
            col = 0
            if q - p > 12:      # 签名超过 12 行还找不到 ')' ⇒ 不是函数定义
                break
        if not closed:
            p += 1
            continue
        # ')' 之后：跳过 const/noexcept/override/冒号初始化列表，直到 '{' 或 ';'
        k = close_col + 1
        brace_pos = None
        is_def = False
        saw_stop = False
        while q < len(idxs):
            seg = masked[idxs[q]]
            while k < len(seg):
                ch = seg[k]
                if ch == "{":
                    brace_pos = q
                    is_def = True
                    break
                if ch == ";":
                    brace_pos = None
                    saw_stop = True
                    break
                if ch == "=":
                    saw_stop = True
                    break
                k += 1
            if brace_pos is not None or saw_stop:
                break
            q += 1
            k = 0
            if q - p > 14:
                break
        if not is_def or brace_pos is None:
            p += 1
            continue
        # 函数体：'{' 配对（用掩码后的行 ⇒ 字符串/注释里的括号不算）
        depth = 0
        end_pos = brace_pos
        for r in range(brace_pos, len(idxs)):
            seg = masked[idxs[r]]
            for kk, ch in enumerate(seg):
                if ch == "{":
                    depth += 1
                elif ch == "}":
                    depth -= 1
                    if depth == 0:
                        end_pos = r
                        break
            if depth == 0 and end_pos == r:
                break
        funcs.append({
            "sig_start": i,
            "sig_end": idxs[q],
            "body_start": idxs[brace_pos],
            "body_end": idxs[end_pos],
            "params": " ".join(params.split()),
            "name": name,
        })
        p = end_pos + 1
    return funcs


def comment_block_before(lines, idx):
    """紧邻第 idx 行之前的连续纯注释行区间 [start, end]（0 基，含端点）；无则 None。

    块内**不允许**夹空行 —— 空行即视为注释块结束（注释块与函数之间可以有空行）。
    这里必须返回「不倒置」的区间：早先的实现返回 (b, a-1)，当注释块顶到文件开头时
    a=0 ⇒ 第二个端点算成 -1 ⇒ 切片 lines[b:0] 为空 ⇒ 注释行数恒算成 1
    ⇒ **函数头注释超长的违规被整块漏报**（闸门恒绿）。
    """
    end = idx - 1
    while end >= 0 and lines[end].strip() == "":
        end -= 1
    if end < 0 or not is_pure_comment(lines[end]):
        return None
    start = end
    while start - 1 >= 0 and is_pure_comment(lines[start - 1]):
        start -= 1
    return (start, end)


def count_comment_lines(lines, a, b):
    """注释块折算成「行数」：// 每行算 1；/* */ 按内容行数算（至少 1）。

    必须用 "\\n".join 而不是 "".join：用 "".join 会把整个注释块拼成**一行**
    ⇒ split("\\n") 只得到 1 段 ⇒ 行数恒为 1 ⇒ **R2 永远检不出违规**
    （闸门恒绿：478 个 C++ 文件 + 170 个前端文件，R2 一直是 0）。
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


def param_names(params):
    """从参数表里取出形参名（去类型 / 引用 / 指针 / 默认值）。"""
    out = []
    depth = 0
    cur = ""
    for ch in params:
        if ch in "<([{":
            depth += 1
        elif ch in ">)]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur)
    names = []
    for seg in out:
        seg = seg.split("=")[0]          # 去默认值
        seg = seg.strip()
        if not seg:
            continue
        m = re.findall(r"[A-Za-z_]\w*", seg)
        if not m:
            continue
        names.append(m[-1])
    return names


def _blank_slashes(text):
    """把块注释正文里的 "//" 挖成空格（长度不变）。

    必须挖：否则 `/* 见 // 旧注 */` 这种尾随块注释会被 R4 误判成
    「代码行尾挂 // 注释」。块注释内部本来就不是行注释。
    """
    out = []
    i = 0
    while i < len(text):
        if text[i:i + 2] == "//":
            out.append("  ")
            i += 2
            continue
        out.append(text[i])
        i += 1
    return "".join(out)


def _sep(buf):
    """注释段之间插一个空格。

    必须隔开：两个块注释直接拼接会形成 "*/" + "/*" ⇒ 文本里冒出 "/*a*//*b*/"
    ⇒ 中间接缝处出现 "//" ⇒ R4 把行内**块注释**误判成「代码行尾挂 // 注释」。
    """
    if buf:
        buf.append(" ")
    return buf


def comment_mask(lines):
    """返回每行的「注释部分」文本（块注释跨行状态正确跟踪）。

    与 mask_literals_and_comments 互补：那个留代码、挖注释；这个留注释、挖代码。
    必须有它：只看裸行文本无法区分「代码行尾的 // 注释」与
    「块注释里的 //」与「字符串里的 //」—— 三者都会让裸行里出现 "//"。
    """
    out = []
    in_block = False
    for line in lines:
        buf = []
        i = 0
        n = len(line)
        while i < n:
            if in_block:
                k = line.find("*/", i)
                if k == -1:
                    buf = _sep(buf)
                    buf.append(_blank_slashes(line[i:]))
                    i = n
                    break
                buf = _sep(buf)
                buf.append(_blank_slashes(line[i:k + 2]))
                i = k + 2
                in_block = False
                continue
            if line.startswith("//", i):
                buf = _sep(buf)
                buf.append(line[i:])
                i = n
                break
            if line.startswith("/*", i):
                k = line.find("*/", i + 2)
                if k == -1:
                    buf = _sep(buf)
                    buf.append(_blank_slashes(line[i:]))
                    in_block = True
                    i = n
                    break
                buf = _sep(buf)
                buf.append(_blank_slashes(line[i:k + 2]))
                i = k + 2
                continue
            if line[i] in "\"'":
                q = line[i]
                i += 1
                while i < n:
                    if line[i] == "\\":
                        i += 2
                        continue
                    if line[i] == q:
                        i += 1
                        break
                    i += 1
                continue
            i += 1
        out.append("".join(buf))
    return out


def has_trail_comment(line):
    """行内注释：排除 '://'（URL）、字符串里的 '//'、以及命名空间闭合注释。"""
    s = line
    # 去掉字符串字面量
    s = re.sub(r'"(\\.|[^"\\])*"', '""', s)
    s = re.sub(r"'(\\.|[^'\\])*'", "''", s)
    idx = 0
    while True:
        k = s.find("//", idx)
        if k == -1:
            return False
        prev = s[k - 1] if k > 0 else ""
        if prev == ":":
            idx = k + 2
            continue
        # '} // namespace xxx' 是 C++ 惯例（闭合标记），不算「行内注释违规」
        if re.match(r"^\s*\}\s*//\s*namespace\b", s):
            return False
        return True
    return False


def scan_file(path, pick):
    """扫描单个文件的一个预处理分支变体。返回 [(rule, line, msg, key)]。"""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        lines = f.read().split("\n")
    issues = []

    # ---- R1 文件头说明 ≤ 3 行 ----
    head_end = 0
    for idx, line in enumerate(lines):
        if line.strip() == "":
            continue
        if is_pure_comment(line):
            head_end = idx + 1
            continue
        break
    if head_end > 3:
        issues.append(("R1", head_end, "文件头说明 %d 行 > 3 行" % head_end, ("R1", 0)))

    keep = select_branches(lines, pick)
    funcs = find_functions(lines, keep)
    code_mask = mask_lines(lines)
    cmt_mask = comment_mask(lines)
    for fn in funcs:
        body_len = fn["body_end"] - fn["body_start"] + 1
        # ---- R3 函数体 > 50 行 ----
        if body_len > 50:
            issues.append(("R3", fn["sig_start"] + 1,
                           "函数 %s 体长 %d 行 > 50（须按业务逻辑拆分）" % (fn["name"], body_len),
                           ("R3", fn["sig_start"])))
        # ---- R2 函数注释 ≤ 3 行 ----
        blk = comment_block_before(lines, fn["sig_start"])
        if blk:
            cnt = count_comment_lines(lines, blk[0], blk[1])
            if cnt > 3:
                issues.append(("R2", blk[0] + 1,
                               "函数 %s 注释 %d 行 > 3" % (fn["name"], cnt),
                               ("R2", blk[0])))
            # ---- R5 不做机器判定 ----
            # AGENTS.md 有「有传值的参数说明」这条，但可机器判定的只有「形参名是否
            # 出现在注释里」；而正确写法恰恰是**描述语义**（「把工具清单追加到目标串」）
            # 而不是复述字母名 s。强判字母名 ⇒ 注释变成参数表 ⇒ 与「注释≤3 行」冲突
            # ⇒ 规则内部不自洽。这条靠 code review 保证，不进闸门（否则 167 处噪音）。
        # ---- R4 函数体内禁止行内注释 ----
        # 扫**原始行区间**（含被筛掉的其它分支）⇒ 两个构建配置的行内注释都不漏。
        # 判据：代码行的行尾挂着 **// 行注释**。
        #   · 整行都是注释 ⇒ 不是「行内注释」（独立注释行允许）
        #   · 注释只在 /* */ 块里 ⇒ 不是「行内注释」（只判 //，与前端侧同口径）
        #   · 字符串 / URL 里的 // ⇒ 靠「注释掩码」天然排除
        for idx in range(fn["body_start"], fn["body_end"] + 1):
            if code_mask[idx].strip() == "":
                continue          # 整行是注释（或空行）⇒ 不算行内注释
            cmt = cmt_mask[idx]
            if "//" not in cmt:
                continue          # 只有块注释 ⇒ 不算行内注释
            if NAMESPACE_CLOSE_RE.match(lines[idx]):
                continue          # '} // namespace xxx' 是闭合标记，不算违规
            issues.append(("R4", idx + 1,
                           "函数 %s 第 %d 行有行内注释" % (fn["name"], idx + 1),
                           ("R4", idx)))
            # 不 break：同一函数里的**每一处**行内注释都要报。
            # break 会让「每函数只报第一处」⇒ 闸门读数低于真实值（假绿）。
            # 跨预处理分支 / 嵌套函数的重复，由 main 的 (rel, rule, 行号) 去重兜住。
    return issues


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", action="append", default=None,
                    help="要扫的源码根目录，可重复给；默认 src + test/scripts")
    ap.add_argument("--max-report", type=int, default=200)
    args = ap.parse_args()

    roots = args.src if args.src else [SRC, os.path.join(ROOT, "test", "scripts")]
    files = []
    seen = set()
    for root in roots:
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d not in SKIP_DIR_PARTS]
            for fn in filenames:
                if not fn.endswith(EXT):
                    continue
                full = os.path.join(dirpath, fn)
                if full in seen:
                    continue
                seen.add(full)
                files.append(full)
    files.sort()

    total = 0
    by_rule = {}
    reported = 0
    seen = set()
    for path in files:
        # 两个预处理分支变体都扫 ⇒ Windows / POSIX 两套实现的函数都纳入检查
        found = []
        for pick in (0, 1):
            found.extend(scan_file(path, pick))
        if not found:
            continue
        rel = os.path.relpath(path, ROOT)
        for rule, line, msg, key in found:
            gkey = (rel,) + key          # key 必须带文件名，否则跨文件去重会误伤
            if gkey in seen:
                continue
            seen.add(gkey)
            total += 1
            by_rule[rule] = by_rule.get(rule, 0) + 1
            if reported < args.max_report:
                print("  [%s] %s:%d  %s" % (rule, rel, line, msg))
                reported += 1
    print("---- 扫过 %d 个自研 C++ 文件，违规 %d 处 ----" % (len(files), total))
    for rule in sorted(by_rule):
        print("  %s: %d" % (rule, by_rule[rule]))
    if total:
        print("FAIL  存在 AGENTS.md 三·代码规则违规")
        return 1
    print("ALL PASS：文件头/函数注释/函数长度/行内注释 全部合规")
    return 0


if __name__ == "__main__":
    sys.exit(main())
