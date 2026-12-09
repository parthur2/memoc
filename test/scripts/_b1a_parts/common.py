# -*- coding: utf-8 -*-
"""B1a 对账的公共部分：仓库路径、基准 commit、结果收集器、源码读取。"""
import os
import subprocess

# 仓库根（本文件在 test/scripts/_b1a_parts/ 下 ⇒ 上溯三级）。
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                    "..", "..", ".."))

# 🔴 「旧版」基准**必须钉在固定 commit**，不能用 HEAD。
#    原因：本脚本是**永久闸门**（搬迁已落 master，HEAD 就是新版了）。
#    用 HEAD 当基准 ⇒ 搬迁一提交就再也找不到「旧 SQL」⇒ 脚本整体失效（会报
#    「旧源码里找不到该 SQL」+「结果集比对：没有任何可比较的样本」）。
#    OLD_REV = 搬迁**之前**的那个提交（B0「ws 抽成独立模块」= 50715ff）；
#    它的 midware_storage_message.cpp / midware_storage_impl.h 里还是**旧写法**。
#    ⇒ 脚本恒定回答一个问题：「今天 model 层的 SQL 行为 == 当初从 midware 搬走时
#      那份 midware SQL 的行为吗？」—— 语义漂移（谁改了 WHERE / JOIN / 字段）会立刻变红。
#    ⚠️ 若将来**有意**改动这些 SQL 的语义，必须同步更新本 pin 并在本文件写明改动理由。
OLD_REV = "50715ff"

PASS, FAIL = [], []


def ok(name, detail=""):
    PASS.append(name)
    print(f"  PASS  {name}{(' — ' + detail) if detail else ''}")


def bad(name, detail=""):
    FAIL.append(name)
    print(f"  FAIL  {name}{(' — ' + detail) if detail else ''}")


def git_show(rel_path, rev=None):
    """取某修订版下的文件内容；取不到返回 None。"""
    r = subprocess.run(["git", "-C", ROOT, "show", f"{rev or OLD_REV}:{rel_path}"],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    return r.stdout if r.returncode == 0 else None


def read_worktree(rel):
    p = os.path.join(ROOT, rel)
    if not os.path.exists(p):
        return None
    with open(p, "r", encoding="utf-8") as f:
        return f.read()


def old_text(rel):
    return git_show(rel) or ""
