#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""scan_js_props_contract_selftest.py —— props 契约闸门的自证（防闸门恒绿）。

闸门恒绿比代码违规更隐蔽：一个「从没报过红」的检查等于没有检查。
所以这里用**合成违规样本**逐条断言「必须报红」，并额外做一次
**事故写法反向验证**（把真实 App.jsx 改回 2026-10-25 白屏事故的写法 ⇒ 必须报红）。

用例：
    1 合成合法样本            → 0 违规
    2 合成 R1 违规（app 解构了生产者不给的键）→ 必报红且点名该键
    3 合成 R2 违规（模块 import 被 props 解构遮蔽）→ 必报红且点名该名字
    4 真实仓库现状            → 0 违规（回归基线）
    5 事故写法反向验证（改坏真实 App.jsx 副本）→ 必报红且点名 projectsOfWorkspace
    6 生产者侧改坏（删掉 useAppState 返回的一个键）→ 必报红

跑法：python test/scripts/scan_js_props_contract_selftest.py
输出：[PASS]/[FAIL] 逐条 + 末尾 Total: <pass>/<total> (<percent>%)
"""
import os
import re
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

import scan_js_props_contract as G  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REAL_SRC = os.path.join(ROOT, "webui", "src")

PASSED = []
FAILED = []


def check(name, cond, detail=""):
    if cond:
        PASSED.append(name)
        print("[PASS] %s" % name)
    else:
        FAILED.append(name)
        print("[FAIL] %s" % name)
        if detail:
            print("       %s" % detail)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


# --------------------------------------------------------------------------
# 合成样本
# --------------------------------------------------------------------------
SYN_HOOK = """\
// 合成的 app hook。
export function useAppState() {
  const shell = useShellState()
  return {
    ...shell,
    state: { activeSessionId: 1 },
    theme: 'dark',
    setTheme: (v) => v,
  }
}

function useShellState() {
  return {
    railOpen: true,
    setRailOpen: (v) => v,
  }
}
"""

SYN_APP_OK = """\
// 合成的消费方。
import { projectsOfWorkspace } from './lib/projects'
import { useAppState } from './app/useAppState'

function useAppBundle() {
  const appState = useAppState()
  return {
    ...appState,
  }
}

export default function App() {
  const app = useAppBundle()
  const { state, theme, railOpen, setRailOpen } = app
  return { state, theme, railOpen, setRailOpen }
}
"""

SYN_APP_R1 = SYN_APP_OK.replace(
    "const { state, theme, railOpen, setRailOpen } = app",
    "const { state, theme, railOpen, setRailOpen, projectsOfWorkspace } = app",
)

SYN_APP_R2 = """\
// 合成的消费方：import 的名字被 props 解构遮蔽。
import { projectsOfWorkspace } from './lib/projects'

function Widget(props) {
  const { projectsOfWorkspace } = props
  return { projectsOfWorkspace }
}
"""


def make_synth(tmp, app_text, hook_text=SYN_HOOK):
    src = os.path.join(tmp, "src")
    write(os.path.join(src, "app", "useAppState.js"), hook_text)
    write(os.path.join(src, "App.jsx"), app_text)
    write(os.path.join(src, "lib", "projects.js"), "export const projectsOfWorkspace = () => []\n")
    return src


def names_of(violations):
    return " ".join(v["msg"] for v in violations)


def main():
    tmp = tempfile.mkdtemp(prefix="props_contract_selftest_")
    try:
        # ---- 1 合成合法样本 ----
        src = make_synth(os.path.join(tmp, "ok"), SYN_APP_OK)
        v = G.scan(src)
        check("用例1 合成合法样本 → 0 违规", not v, "报了：%s" % names_of(v))

        # ---- 2 合成 R1 违规 ----
        src = make_synth(os.path.join(tmp, "r1"), SYN_APP_R1)
        v = G.scan(src)
        hit = [x for x in v if x["rule"] == "R1" and "projectsOfWorkspace" in x["msg"]]
        check("用例2 合成 R1 违规（app 解构生产者不给的键）→ 必报红并点名",
              bool(hit), "R1 违规 %d 条：%s" % (len(v), names_of(v)))

        # ---- 3 合成 R2 违规 ----
        src = make_synth(os.path.join(tmp, "r2"), SYN_APP_R2)
        v = G.scan(src)
        hit = [x for x in v if x["rule"] == "R2" and "projectsOfWorkspace" in x["msg"]]
        check("用例3 合成 R2 违规（模块 import 被 props 解构遮蔽）→ 必报红并点名",
              bool(hit), "R2 违规 %d 条：%s" % (len(v), names_of(v)))

        # ---- 4 真实仓库现状 ----
        v = G.scan(REAL_SRC)
        check("用例4 真实仓库现状 → 0 违规", not v, "报了 %d 条：%s" % (len(v), names_of(v)[:300]))

        # ---- 5 事故写法反向验证 ----
        #     把真实 App.jsx 改回 2026-10-25 白屏事故的写法（5 个模块 import 被 app 解构遮蔽）
        #     ⇒ 闸门必须报红 —— 这是「闸门真在测这件事」的证据。
        ab = os.path.join(tmp, "ab")
        shutil.copytree(REAL_SRC, os.path.join(ab, "src"))
        app_path = os.path.join(ab, "src", "App.jsx")
        with open(app_path, "r", encoding="utf-8", newline="") as fh:
            text = fh.read()
        old = "const { draftTask, state, homeStore, pendingProjectId, setPendingProjectId, composerAddProject, focus, setSettingsTab, setSettingsOpen } = app"
        new = ("const { draftTask, state, DRAFT_SID, homeStore, projectsOfWorkspace, pendingProjectId, "
               "setPendingProjectId, composerAddProject, focus, readTextFile, setSettingsTab, "
               "setSettingsOpen } = app")
        if old not in text:
            check("用例5 事故写法反向验证 → 锚点命中（改坏副本）", False,
                  "没找到要改坏的那行解构 —— 闸门脚本与真实代码脱节了")
        else:
            with open(app_path, "w", encoding="utf-8", newline="") as fh:
                fh.write(text.replace(old, new, 1))
            v = G.scan(os.path.join(ab, "src"))
            hit = [x for x in v if "projectsOfWorkspace" in x["msg"]]
            check("用例5 事故写法反向验证（改回白屏写法）→ 必报红并点名 projectsOfWorkspace",
                  bool(hit), "报了 %d 条：%s" % (len(v), names_of(v)[:300]))
            # 恢复后必须重新变绿（闸门不是「一旦报红就永远红」）
            with open(app_path, "w", encoding="utf-8", newline="") as fh:
                fh.write(text)
            v2 = G.scan(os.path.join(ab, "src"))
            check("用例5b 恢复后重新变绿", not v2, "恢复后仍报 %d 条：%s" % (len(v2), names_of(v2)[:200]))

        # ---- 6 生产者侧改坏 ----
        #     从 useAppState 的返回值里删掉一个 App.jsx 正在解构的键 ⇒ R1 必须报红
        ab2 = os.path.join(tmp, "ab2")
        shutil.copytree(REAL_SRC, os.path.join(ab2, "src"))
        st_path = os.path.join(ab2, "src", "app", "useAppState.js")
        with open(st_path, "r", encoding="utf-8", newline="") as fh:
            st = fh.read()
        if "railRefreshTick, setRailRefreshTick," not in st:
            check("用例6 生产者侧改坏 → 锚点命中", False, "useAppState.js 里找不到 railRefreshTick 返回项")
        else:
            with open(st_path, "w", encoding="utf-8", newline="") as fh:
                fh.write(st.replace("railRefreshTick, setRailRefreshTick,",
                                    "setRailRefreshTick,", 1))
            v = G.scan(os.path.join(ab2, "src"))
            hit = [x for x in v if x["rule"] == "R1" and "railRefreshTick" in x["msg"]]
            check("用例6 生产者侧改坏（删掉生产者返回的键）→ R1 必报红并点名",
                  bool(hit), "报了 %d 条：%s" % (len(v), names_of(v)[:300]))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    total = len(PASSED) + len(FAILED)
    pct = (len(PASSED) * 100 // total) if total else 0
    print("============")
    print("Total: %d/%d (%d%%)" % (len(PASSED), total, pct))
    if FAILED:
        for f in FAILED:
            print("  FAILED: %s" % f)
        return 1
    print("ALL PASS：props 契约闸门对合成违规与真实事故写法都咬得住（不是恒绿闸门）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
