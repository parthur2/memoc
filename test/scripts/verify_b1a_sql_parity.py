#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
B1a SQL 归位对账 —— 「跨表读 SQL 从 midware 搬到 model 层」的行为等价证明。

三层证据（缺一不可）：
  ① 文本层：旧 midware 源码（**钉在固定 commit OLD_REV**，不能用 HEAD —— 搬迁已落 master，
     HEAD 就是新版了）与新 model 层源码的 SQL **逐字一致**。
     · 裸 SQL 形态 → 按 C++ 字面量拼接规则（隐式相邻拼接 + 显式 '+'）还原运行时文本后逐字比对。
     · QueryCond 形态 → 从新源码解析 {table, fields, wheres, limit}，渲染成等价 SQL 再比对。
  ② 拼接层：日志统一流的**动态尾巴**（WHERE/ORDER BY/LIMIT 片段）也必须逐条一致。
  ③ 结果层：在真实库（build/release/.memoc/workspace 下 project.db，只读）上，
     对每个会话分别跑「旧实现实际会发的 SQL」与「新实现实际会发的 SQL」，比对结果集完全相同。

实现拆分（本文件只做编排，逻辑在同目录 _b1a_parts/ 下，各文件均 < 30KB）：
  _b1a_parts/common.py    路径常量 / 基准 commit / 结果收集 / 源码读取
  _b1a_parts/cpp_lex.py   C++ 词法层
  _b1a_parts/cmp_utils.py 比较工具
  _b1a_parts/checklist.py 对账清单与运行时 SQL 拼接
  _b1a_parts/layers.py    三层证据

用法：
  python test/scripts/verify_b1a_sql_parity.py
退出码：0 = 全绿；1 = 有不一致。
"""
import os
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")
except Exception:  # noqa: BLE001
    pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from _b1a_parts.common import FAIL, PASS  # noqa: E402
from _b1a_parts.layers import result_layer, tail_layer, text_layer  # noqa: E402


if __name__ == "__main__":
    print("=" * 70)
    print("B1a SQL 对账 —— 跨表读 SQL 搬迁的行为等价证明")
    print("=" * 70)
    text_layer()
    tail_layer()
    result_layer()
    print("\n" + "=" * 70)
    print(f"PASS {len(PASS)} / FAIL {len(FAIL)}")
    if FAIL:
        print("失败项：")
        for f in FAIL:
            print(f"  - {f}")
        sys.exit(1)
    print("全部一致 —— SQL 搬迁未改变任何查询行为。")
    sys.exit(0)
