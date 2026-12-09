#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_think_timeout.py —— 「思考超长」判定的回归闸门

钉住三件事（改动一改就红）：
  1. 配置：整轮墙钟 20 分钟 / 思考段 15 分钟（defaults + settings + registry seed 三处一致）。
  2. 提示词：重试时发给 LLM 的「换思路」文案。
  3. 代码路径：think 超时检测、中断标志、重试前落库、error 文案四处都在。

用法：python test/scripts/verify_think_timeout.py
退出码 0 = 全过；1 = 有失败项。
"""
import io
import os
import re
import sys

sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8', errors='replace')

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
g_fail = 0


def check(cond, name, detail=''):
    global g_fail
    if cond:
        print('PASS  %s' % name)
    else:
        g_fail += 1
        print('FAIL  %s   %s' % (name, detail))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding='utf-8') as f:
        return f.read()


# ---------- 1. 配置：20 分钟 / 15 分钟 ----------
d = read('src/agent/infra/entity/defaults.h')
check('kDefaultRoundTimeoutMs = 1200000' in d,
      '整轮墙钟默认 20 分钟(defaults.h)', '找不到 kDefaultRoundTimeoutMs = 1200000')
check('kDefaultThinkTimeoutMs = 900000' in d,
      '思考段默认 15 分钟(defaults.h)', '找不到 kDefaultThinkTimeoutMs = 900000')

s = read('src/utils/support/settings.h')
check('int round_timeout_ms = 1200000;' in s,
      'settings.round_timeout_ms = 20 分钟', 'settings.h 里 round_timeout_ms 不是 1200000')
check('int think_timeout_ms = 900000;' in s,
      'settings.think_timeout_ms = 15 分钟', 'settings.h 里 think_timeout_ms 不是 900000')

seed = read('src/storage/model/schema/registry_seed_round.h')
check("'round_timeout_ms', '1200000'" in seed,
      'registry seed: round_timeout_ms = 1200000', '种子值不对')
check("'think_timeout_ms', '900000'" in seed,
      'registry seed: think_timeout_ms = 900000', '种子缺 think_timeout_ms')

# ---------- 2. 配置接线：registry → settings → ctx ----------
ms = read('src/midware/_util/midware_storage_settings.cpp')
check('"agent.round", "think_timeout_ms"' in ms,
      'registry 读取 think_timeout_ms', 'midware_storage_settings.cpp 未读 think_timeout_ms')
ac = read('src/midware/config/agent_config.cpp')
check('think_timeout_ms = st.think_timeout_ms;' in ac,
      'AgentContext 灌入 think_timeout_ms', 'agent_config.cpp 未灌 think_timeout_ms')
ctx = read('src/agent/infra/entity/context.h')
check('int think_timeout_ms = kDefaultThinkTimeoutMs;' in ctx,
      'AgentContext 有 think_timeout_ms 字段', 'context.h 缺字段')
check('stream_abort' in ctx,
      'AgentContext 有 stream_abort 中断标志', 'context.h 缺 stream_abort')

# AgentConfig 承载字段（不然 midware 编译不过：未声明的标识符）
ah = read('src/midware/config/agent_config.h')
check('int         think_timeout_ms = 900000;' in ah,
      'AgentConfig 有 think_timeout_ms 字段', 'agent_config.h 缺字段')
check('int         round_timeout_ms = 1200000;' in ah,
      'AgentConfig.round_timeout_ms 默认 20 分钟', 'agent_config.h 的 round_timeout_ms 还是旧值')

# AgentConfig → AgentContext 的灌入点
ca = read('src/midware/chat/chat_assemble.cpp')
check('ctx.think_timeout_ms = acfg.think_timeout_ms;' in ca,
      'ctx 灌入 think_timeout_ms', 'chat_assemble.cpp 没灌 think_timeout_ms')

# 子 Agent 必须用**独立**的中断标志（父子共享 shared_ptr 会互相掐流）
sar = read('src/agent/product/subagent/sub_agent_runner.cpp')
check('c.stream_abort = std::make_shared<std::atomic<bool>>(false);' in sar,
      '子 Agent 用独立的中断标志', '子 Agent 继承了父的 stream_abort ⇒ 会互相掐流')

# ---------- 3. 提示词文案 ----------
tt = read('src/agent/product/round/think_timeout.cpp')
check('您的思维链过长导致超过' in tt and '分钟，可能陷入了死循环中，请尝试换种思路来处理用户需求' in tt,
      '重试提示词文案与用户给定一致', 'think_timeout.cpp 里的提示词对不上')

# ---------- 4. 代码路径 ----------
re_ = read('src/agent/product/round/round_exec.cpp')
check('checkThinkTimeout' in re_,
      'think 超时检测函数存在', 'round_exec.cpp 里没有 checkThinkTimeout')
check('state->think_only_since_ms = 0;' in re_,
      '出现正文/工具调用时重置思考计时', 'think_only_since_ms 没被重置')
check('ctx.stream_abort->store(true)' in re_,
      'think 超时会置中断标志', '没有置 stream_abort')
check('state->think_timeout = false;' in re_,
      '重试前重置 think 超时状态',
      'resetStreamAcc 没清 think_timeout ⇒ 第二次 attempt 会立即误判超时')

hm = read('src/agent/infra/http/http_manager.cpp')
check('ctx.stream_abort' in hm and 'aborted = true;' in hm,
      'http 层响应中断标志并停读流', 'http_manager.cpp 没接 stream_abort')

rc = read('src/agent/product/round/round.cpp')
check('persistPendingAttempt' in rc,
      '重试前把未落库的 think/正文落库', 'round.cpp 没调 persistPendingAttempt')
check('appendThinkTimeoutHint' in rc,
      '重试时追加换思路提示', 'round.cpp 没调 appendThinkTimeoutHint')
check('单轮总时长上限' in rc and '判定为死循环' in rc,
      'error 文案区分两种超时', 'error 文案没写清超时类型')

# ---------- 5. 落库不重复：append 语义 + 重试前先建行 ----------
check('ensureRoundRow' in tt,
      '重试前落库先确保 roundlist 行存在',
      'appendThink 是 UPDATE，行不存在会丢内容')
check('RoundEnvelope' in tt,
      '落库前发 RoundEnvelope 建行', 'think_timeout.cpp 没发 RoundEnvelope')

# ---------- 6. 新文件进工程 ----------
cm = read('cmake/memoc_agent.cmake')
check('think_timeout.cpp' in cm,
      'think_timeout.cpp 已加入 cmake 工程', 'cmake 里没登记新文件')

print('=' * 60)
if g_fail:
    print('FAIL  %d 项断言未通过' % g_fail)
    sys.exit(1)
print('ALL PASS：思考超时判定 / 提示词 / 落库 / 配置接线 全部合规')
sys.exit(0)
