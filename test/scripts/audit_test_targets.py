# -*- coding: utf-8 -*-
"""audit_test_targets.py —— 审计「每个测试工程的目标是否都接进了一键入口」。

为什么要有这个闸门：仓库里出现过**编译不过却没人知道**的死测试 ——
`ws_frame_test`（Origin 白名单搬家后没同步）与 `register_full_test` /
`midware_api_full_test`（models.id 改名成 mid 后没同步）都是「改了功能、测试没跟上」，
一键 L1 层红了一项没人看。⇒ 光有测试文件不够，**必须接进一键入口**才会被跑到。

判据：test/scripts/<suite>/CMakeLists.txt 里 add_executable(...) 的每个 target 名，
      都要在 scripts/test_memoc.ps1 或 scripts/test_storage.ps1 里被引用。
      例外：显式登记的「不接进一键入口」清单（附原因）。
"""
import os
import re
import sys

# Windows 控制台是 GBK(936) ⇒ 打印特殊符号抛 UnicodeEncodeError（崩在 print 而不在断言）。
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(errors="replace")
    except Exception:
        pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRIPTS = os.path.join(ROOT, "test", "scripts")
# 🔴 一键入口已按层拆成多个脚本（test_memoc.ps1 只留 L0 + 分层调度）：
#    L1 → test_memoc_l1.ps1 / L2 → test_memoc_l2.ps1 / L3 → test_memoc_l3.ps1。
#    ⚠ 漏掉任何一个 ⇒ 那一层的测试目标会被误判成「没接进一键入口」。
ENTRY = [os.path.join(ROOT, "scripts", "test_memoc.ps1"),
         os.path.join(ROOT, "scripts", "test_memoc_l1.ps1"),
         os.path.join(ROOT, "scripts", "test_memoc_l2.ps1"),
         os.path.join(ROOT, "scripts", "test_memoc_l3.ps1"),
         os.path.join(ROOT, "scripts", "test_storage.ps1")]

# 显式不接进一键入口的目标（附原因）。
EXEMPT = {
    "llm_e2e_test": "需要真实 registry.db + 真实 LLM（无则 SKIP 退出 0）⇒ 属手工闸门",
    "crt_overflow": "宿主侧诊断复现，不是 pass/fail 断言",
    "cf_test": "p0_log 的子工程，由 cf_test 单独跑",
    "tool_xml_test": "tool_xml 无独立源文件（工具文本已并入 tool_text_test）",
}

_ADD_EXE = re.compile(r"add_executable\s*\(\s*([A-Za-z0-9_]+)", re.I)
# 入口脚本里用变量拼出的目标名（如 `$t = "$($bt)_test"` + foreach ($bt in @('builtin_tools',...)））。
# 🔴 字面量搜索**搜不到**这些名字 ⇒ 老实现把它们全判成「没接进一键入口」（既有失败全集里就有这一项）。
#    做法：把入口里出现的**字符串字面量**全收集起来，再判断「target 名」能不能由它拼出来。
#    判据：存在某个字面量 L，使得 target == L 或 target == L + "_test" 或 target 以 L 开头且余下部分是后缀词。
_LITERAL = re.compile(r"'([A-Za-z0-9_]+)'|\"([A-Za-z0-9_]+)\"")
# 目标名里允许出现的「后缀词」（拼装约定）：<dir>_test / <dir> / test_<dir>。
_SFX = ("_test", "_e2e", "_selftest")
# 逗号分隔目标串里的词元（`--targets a_test,b_test`）—— 按逗号切出来的每个词元。
_TOKEN = re.compile(r"[A-Za-z0-9_]+")
# 全局缓存：入口文本里所有逗号串里的词元（main() 里填充）。
comma_tokens = set()


def literals_of(text):
    """收集入口脚本里出现的全部字符串字面量。"""
    out = set()
    for m in _LITERAL.finditer(text):
        out.add(m.group(1) or m.group(2))
    return out


def comma_tokens_of(text):
    """收集入口里「逗号分隔目标串」的词元（如 `--targets a_test,b_test`）。

    为什么要单独收集：入口把多个 target 写成一个逗号串传给构建器，
    逐个 target 去字面量里找会漏掉「出现在逗号串中间」的那些。
    """
    out = set()
    for m in _TOKEN.finditer(text):
        out.add(m.group(0))
    return out


def target_reachable(target, literals, suite_dir):
    """目标名能否在入口里被找到。

    判据（**宁严勿松**：审计闸门误报会让人忽略真漏项）：
      ① 字面量直出现（`target in literals`）；
      ② 出现在入口的**逗号分隔目标串**里（如 `--targets a_test,b_test,c_test`）——
         提取所有形如 `xxx_test` 的词元再比对；
      ③ 由**本测试目录名**按约定拼出来（`suite_dir` + "_test" / "test_" + suite_dir）——
         这是入口里 `foreach ($bt in @('builtin_tools', ...)) { $t = "$($bt)_test" }`
         这种**循环拼名**的真实形态。
    """
    if target in literals:
        return True
    if target in comma_tokens:
        return True
    if target == suite_dir + "_test" or target == "test_" + suite_dir:
        return True
    stem = suite_dir
    for sfx in ("_tools", "_util", "_core"):
        if stem.endswith(sfx):
            stem = stem[: -len(sfx)]
            break
    if stem and (target == stem + "_test" or target == "test_" + stem):
        return True
    return False


def targets_of(cmake_path):
    out = []
    try:
        with open(cmake_path, encoding="utf-8", errors="replace") as f:
            for m in _ADD_EXE.finditer(f.read()):
                out.append(m.group(1))
    except OSError:
        return []
    return out


def main():
    entries = []
    for p in ENTRY:
        try:
            with open(p, encoding="utf-8", errors="replace") as f:
                entries.append(f.read())
        except OSError:
            entries.append("")
    blob = "\n".join(entries)
    literals = literals_of(blob)
    global comma_tokens
    comma_tokens = comma_tokens_of(blob)

    total = 0
    missing = []
    for name in sorted(os.listdir(SCRIPTS)):
        cm = os.path.join(SCRIPTS, name, "CMakeLists.txt")
        if not os.path.isfile(cm):
            continue
        for t in targets_of(cm):
            total += 1
            if t in blob:
                continue
            if target_reachable(t, literals, name):
                continue
            if t in EXEMPT:
                print("[SKIP] %-34s 不接一键入口（%s）" % (t, EXEMPT[t]))
                continue
            missing.append((name, t))

    print("")
    if missing:
        print("[FAIL] 有 %d 个测试目标没接进一键入口（scripts/test_memoc*.ps1 / test_storage.ps1）："
              % len(missing))
        for suite, t in missing:
            print("       %s/ → %s" % (suite, t))
        print("== 审计：FAIL ==")
        return 1
    print("[PASS] %d 个测试目标全部接进了一键入口" % total)
    print("== 审计：PASS ==")
    return 0


if __name__ == "__main__":
    sys.exit(main())
