// infra/http/http_manager.h —— HttpManager 模块入口(SSE/HTTP 底层执行)
// 直接 inline 实现 HttpConnPool / HttpExec,避免 forward-decl + unique_ptr 析构问题
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

#include "infra/entity/context.h"

namespace agent::infra {

class HttpManager {
public:
    using Headers = std::unordered_map<std::string, std::string>;
    using StreamCallback = std::function<void(std::string_view chunk, bool is_last)>;

    HttpManager() = default;
    ~HttpManager() = default;
    HttpManager(const HttpManager&) = delete;
    HttpManager& operator=(const HttpManager&) = delete;

    static HttpManager& instance();

    // POST 流式调用
    bool postStream(const AgentContext& ctx,
                    const std::string& url,
                    const Headers& headers,
                    const std::string& body,
                    StreamCallback cb,
                    std::string* err);

    // POST 同步调用
    bool post(const AgentContext& ctx,
              const std::string& url,
              const Headers& headers,
              const std::string& body,
              std::string* response,
              std::string* err);

    // GET
    bool get(const AgentContext& ctx,
             const std::string& url,
             const Headers& headers,
             std::string* response,
             std::string* err);
};

}  // namespace agent::infra