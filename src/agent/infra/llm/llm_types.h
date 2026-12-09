// infra/llm/llm_types.h —— 转发到 infra/entity/chunk.h(向后兼容)
// 历史: LlmChunk 原本定义在此头,现放 entity 层(纯数据类型,product 可 include)。
// 此处保留空 shim,让旧 include 仍能编译(infra 内部及遗留代码)。
#pragma once

#include "infra/entity/chunk.h"

namespace agent::infra {

// LlmChunk 已在 infra/entity/chunk.h 定义,这里是空 shim。

}  // namespace agent::infra