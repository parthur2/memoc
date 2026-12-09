# -*- coding: utf-8 -*-
"""seed_real_registry.py —— 把 agent.tool.desc 三行种进**用户真实** registry.db。

为什么不靠 app 启动时顺带种：app 确实每次 open 都会跑种子（E2E 已证：删掉后 app 补回），
但用户要**现在**就能在库里看到这三个配置。本脚本执行的是与
src/storage/model/schema/registry_schema.h::kRegistrySeed **逐字相同**的语句，
且用 INSERT OR IGNORE（幂等，不覆盖用户改过的值）。

用法：py -3 test/scripts/seed_real_registry.py [--check]
"""
import os
import sqlite3
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REG = os.path.join(ROOT, "build", "release", ".memoc", "workspace", "registry.db")
KEYPATH = "agent.tool.desc"
DESC = "工具说明强制：required/min_len/violation"

# 与 kRegistrySeed 同值（顺序/措辞也一致，便于逐字比对）。
SEED = (("required", "1"), ("min_len", "4"), ("violation", "skip"))


def read_rows(con):
    rows = con.execute("SELECT keyname, val FROM agent_config WHERE keypath=?", (KEYPATH,)).fetchall()
    return {k: v for k, v in rows}


def main():
    check_only = "--check" in sys.argv
    if not os.path.exists(REG):
        print("[skip] 真实 registry.db 不存在: %s" % REG)
        return 0
    con = sqlite3.connect(REG)
    try:
        before = read_rows(con)
        print("[before] %s = %s" % (KEYPATH, before))
        if not check_only:
            now_ms = int(__import__("time").time() * 1000)
            for name, val in SEED:
                con.execute(
                    "INSERT OR IGNORE INTO agent_config(keypath, \"desc\", keyname, val, createtime, lastupdate) "
                    "VALUES (?,?,?,?,?,?)",
                    (KEYPATH, DESC, name, val, now_ms, now_ms))
            con.commit()
        after = read_rows(con)
        print("[after]  %s = %s" % (KEYPATH, after))
        miss = [n for n, _ in SEED if n not in after]
        if miss:
            print("[FAIL] 缺 %s" % miss)
            return 1
        bad = [(n, after[n], v) for n, v in SEED if after[n] != v]
        if bad:
            print("[WARN] 值与种子不同（用户改过，属正常）: %s" % bad)
        print("[ok] agent.tool.desc 三键齐备")
        return 0
    finally:
        con.close()


if __name__ == "__main__":
    sys.exit(main())
