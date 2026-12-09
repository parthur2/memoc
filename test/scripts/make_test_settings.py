# -*- coding: utf-8 -*-
"""make_test_settings.py —— 由运行时配置真源派生一份测试用 settings.json。

输入 = src\\.memoc\\settings.json（模型表真源；程序按 <exeDir>\\.memoc\\settings.json 读）。
输出 = _test\\test_settings.json（llmlog 开关按下面覆写）。
"""
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'src', '.memoc', 'settings.json')
OUT = os.path.join(ROOT, '_test', 'test_settings.json')

if not os.path.exists(SRC):
    sys.exit(f'settings.json 真源不存在：{SRC}')

with open(SRC, encoding='utf-8') as f:
    d = json.load(f)

d['llmlog'] = {
    "trace": True,
    "tool": False,       # 关：llm_tool.jsonl 不应生成
    "request": True,
    "response": False,   # 关：llm_response.jsonl 不应生成
    "content": True,
    "msg": True,
    "loop": True,
    "warn": True
}
with open(OUT, 'w', encoding='utf-8') as f:
    json.dump(d, f, ensure_ascii=False, indent=2)
print('wrote', OUT)
