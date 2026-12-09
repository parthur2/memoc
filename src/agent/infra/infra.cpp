// infra/infra.cpp —— Infra 总入口实现
#include "infra/infra.h"

#include "../../../utils/process.h"

namespace agent::infra {

Infra& Infra::instance() {
    static Infra s;
    return s;
}

// 析构与 shutdown 同源:Manager 只释放一次且指针清零,
// 避免静态析构后再次 shutdown() 把已释放的 Manager 二次 delete。
Infra::~Infra() { shutdown(); }

HttpManager& Infra::http()     { return *http_;    }
StreamManager& Infra::stream() { return *stream_;  }
McpManager&    Infra::mcp()    { return *mcp_;     }
LlmManager&    Infra::llm()    { return *llm_;     }
ToolsManager&  Infra::tools()  { return *tools_;   }
GuardManager&  Infra::guard()  { return *guard_;   }
PromptManager& Infra::prompt() { return *prompt_;  }

bool Infra::init(std::string* err) {
    // 构造所有 Manager 子实例(桩实现:不分配底层句柄)
    if (!http_)    http_    = std::make_unique<HttpManager>();
    if (!stream_)  stream_  = std::make_unique<StreamManager>();
    if (!mcp_)     mcp_     = std::make_unique<McpManager>();
    if (!llm_)     llm_     = std::make_unique<LlmManager>();
    if (!tools_)   tools_   = std::make_unique<ToolsManager>();
    if (!guard_)   guard_   = std::make_unique<GuardManager>();
    if (!prompt_)  prompt_  = std::make_unique<PromptManager>();
    // 子进程管理（Job/进程组 + 监控线程）：proc_* builtin 工具依赖它。
    // proc::Init 幂等 —— memoc 主程序已调过时这里直接返回，不会重建 Job。
    proc::Init();
    ok_ = true;
    return true;
}

void Infra::shutdown() {
    prompt_.reset();
    guard_.reset();
    tools_.reset();
    llm_.reset();
    mcp_.reset();
    stream_.reset();
    http_.reset();
    // 清理本进程启动的整棵子进程树（幂等：memoc 主程序已调过时直接返回）。
    proc::Shutdown();
    ok_ = false;
}

}  // namespace agent::infra