# -*- coding: utf-8 -*-
"""B1a SQL 对账闸门的拆分模块包（每个文件 < 30KB 红线）。

分工：
  common.py    路径常量 / 基准 commit / 结果收集 / 源码读取
  cpp_lex.py   C++ 词法层（字面量抽取、QueryCond 解析、SQL 渲染）
  cmp_utils.py 比较工具（空白与列名归一、SQL 等价判定、按 probe 找 SQL）
  checklist.py 对账清单（PAIRS）与运行时 SQL 拼接
  layers.py    三层证据（①文本层 / ②拼接层 / ③结果层）
"""
