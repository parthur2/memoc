# -*- coding: utf-8 -*-
"""子 Agent 真 LLM 闸门的拆分模块包（每个文件 < 30KB 红线）。

分工：
  conf.py       真 LLM 端点配置（base/model/key/proxy）与 HTTP 直连/代理口径
  probe.py      端点探测（/models、/chat/completions）与服务端上下文上限探测
  case_setup.py 临时工作区 + registry.db 建库 + 种真 LLM + CLI 调用封装
  assertions.py 落库断言（R1~R22）
"""
import os
import sys

# 本包在 test/scripts/_subagent_parts/ 下 ⇒ 上一级是 test/scripts/（sub_agent_e2e_lib / llm_endpoint 在那）。
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
