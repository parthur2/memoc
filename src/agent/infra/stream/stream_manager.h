// infra/stream/stream_manager.h —— StreamManager(SSE chunk 解析底层)
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "infra/entity/context.h"
#include "infra/llm/llm_types.h"

namespace agent::infra {

class StreamManager {
public:
    using RawCallback = std::function<void(std::string_view sse_line)>;

    StreamManager() = default;
    ~StreamManager() = default;
    StreamManager(const StreamManager&) = delete;
    StreamManager& operator=(const StreamManager&) = delete;

    static StreamManager& instance();

    // 解析一条 SSE 行("data: {json}" / "[DONE]")→ 0..N 个 chunk
    //   raw: SSE 原始行(不含 "data: " 前缀也行)
    //   out: 解析出的 chunk 追加到尾部;空 = 无有效内容
    void parseChunks(const AgentContext& ctx, std::string_view raw,
                     std::vector<LlmChunk>& out);
    // 单 chunk 形态(兼容旧调用方):取第一个 chunk,无则返回空 chunk
    LlmChunk parseChunk(const AgentContext& ctx, std::string_view raw_chunk);
    // 累积 tool_call.arguments 分片(OpenAI 流式按片段下发,需拼接才是完整 JSON)
    std::string accumulateToolArgs(const AgentContext& ctx,
                                   const std::string& current,
                                   std::string_view delta);
    // 该 SSE 行是否表示流结束("[DONE]")
    bool isStreamDone(std::string_view raw_chunk);
};

}  // namespace agent::infra
