// infra/infra.h —— Infra 总入口(基础层唯一公共类)
// 业务代码通过 Infra::instance() 拿所有底层能力。infra 子模块具体类放 detail 命名空间,
// product 层不允许 include infra/llm/llm_manager.h 以外的头(由 boundary_check 脚本保证)。
#pragma once

#include <memory>

#include "infra/guard/guard_manager.h"
#include "infra/http/http_manager.h"
#include "infra/llm/llm_manager.h"
#include "infra/tool/mcp/mcp_manager.h"
#include "infra/prompt/prompt_manager.h"
#include "infra/stream/stream_manager.h"
#include "infra/tool/toolsmanager/tools_manager.h"

namespace agent::infra {

class Infra {
public:
    static Infra& instance();

    // 生命周期
    bool init(std::string* err);
    void shutdown();
    bool ok() const { return ok_; }

    // 各 Manager 子入口(返回引用,内部持有 std::unique_ptr)
    HttpManager&    http();
    StreamManager&  stream();
    McpManager&     mcp();
    LlmManager&     llm();
    ToolsManager&   tools();
    GuardManager&   guard();
    PromptManager&  prompt();

private:
    Infra() = default;
    ~Infra();
    Infra(const Infra&) = delete;
    Infra& operator=(const Infra&) = delete;

    std::unique_ptr<HttpManager>    http_;
    std::unique_ptr<StreamManager>  stream_;
    std::unique_ptr<McpManager>     mcp_;
    std::unique_ptr<LlmManager>     llm_;
    std::unique_ptr<ToolsManager>   tools_;
    std::unique_ptr<GuardManager>   guard_;
    std::unique_ptr<PromptManager>  prompt_;
    bool ok_ = false;
};

// 往进程级 builtin 工具基线追加一个工具（产品层在 Agent::init 里注册调度工具用）。
// 同名替换；线程安全。追加后 builtinToolBaseline() 与 midware 的 sharedToolBaseline() 自动生效。
inline void addBuiltinTool(const ToolDef& tool) {
    Infra::instance().tools().addBuiltinTool(tool);
}

}  // namespace agent::infra