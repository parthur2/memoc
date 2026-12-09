// internal/internal.h —— 内部机制层总入口（独立于用户会话的功能性 LLM 对话）
// 这一层放「不面向用户、但要调 LLM」的内部功能：上下文压缩（以后还会有别的）。
// product（会话业务）只负责「什么时候触发」；选材/写 prompt/调 LLM/拿结果都在这一层，机制之间互不影响。
#pragma once

#include "internal/compress/compress_policy.h"
#include "internal/compress/compress_run.h"
#include "internal/internal_def.h"
#include "internal/internal_loader.h"
#include "internal/internal_registry.h"
#include "internal/internal_task.h"
