// infra/http/http_manager.cpp —— HttpManager 实现
// 直接 inline 内部 HttpConnPool / HttpExec(避免 PIMPL + unique_ptr 析构问题)
#include "infra/http/http_manager.h"

#include "support/http_client.h"

namespace agent::infra {

HttpManager& HttpManager::instance() {
    static HttpManager s;
    return s;
}

namespace {

// 从请求头里取 Bearer token(http_client 只支持 Authorization: Bearer <key>)
std::string bearerOf(const HttpManager::Headers& headers) {
    auto it = headers.find("Authorization");
    if (it == headers.end()) return {};
    const std::string& v = it->second;
    const std::string prefix = "Bearer ";
    if (v.rfind(prefix, 0) == 0) return v.substr(prefix.size());
    return v;
}

}  // namespace

bool HttpManager::postStream(const AgentContext& ctx,
                              const std::string& url,
                              const Headers& headers,
                              const std::string& body,
                              StreamCallback cb,
                              std::string* err) {
    agent::http::StreamCallbacks scb;
    // 鉴权头必须透传:LLM 网关按 Authorization 拒绝无 key 的请求
    scb.api_key = bearerOf(headers);
    scb.timeout_sec = 60;
    // 🔴 单轮**总时长**上限：模型持续吐数据时 recv 超时永远不触发（现场空转 29 分钟），
    //    必须有一个总预算才能掐断。<=0 = 不限。
    scb.total_timeout_ms = ctx.round_timeout_ms > 0 ? ctx.round_timeout_ms : 0;
    // 🔴 「思考超长」中断：chunk 层判定死循环时置位 ctx.stream_abort，
    //    这里每收到一行就查 ⇒ 立刻停读流（否则还要空等到整轮墙钟上限）。
    bool abort_flag = false;
    scb.abort = &abort_flag;
    // 🔴 取消判定回调：读流侧每 200ms 问一次 ⇒ 「用户点了取消」不必等下一行数据
    //    才生效（原来只靠 on_line 里查 ⇒ 模型不出 token 时点完取消半天没反应）。
    scb.cancelled = [&ctx]() { return ctx.stream_abort && ctx.stream_abort->load(); };
    bool aborted_out = false;
    scb.aborted = &aborted_out;
    scb.on_line = [&](const std::string& line) {
        if (ctx.stream_abort && ctx.stream_abort->load()) {
            abort_flag = true;
            return;
        }
        if (abort_flag) return;
        bool last = (line == "data: [DONE]" || line.empty());
        cb(line, last);
    };
    auto resp = agent::http::postJsonStream(url, body, scb);
    // 🔴 「被取消」**不是网络失败**：err 留空（上层按正常收口处理），
    //    上层据 ctx.stream_abort 判 reason=cancelled（不是 failed）。
    if (resp.error_kind == "cancelled") {
        if (err) err->clear();
        return true;
    }
    if (!resp.ok) {
        if (err) *err = resp.error;
        return false;
    }
    return true;
}

bool HttpManager::post(const AgentContext&,
                        const std::string& url,
                        const Headers& headers,
                        const std::string& body,
                        std::string* response,
                        std::string* err) {
    auto resp = agent::http::postJson(url, body, bearerOf(headers));
    if (!resp.ok) {
        if (err) *err = resp.error;
        return false;
    }
    if (response) *response = std::move(resp.body);
    return true;
}

bool HttpManager::get(const AgentContext&,
                       const std::string& url,
                       const Headers& headers,
                       std::string* response,
                       std::string* err) {
    auto resp = agent::http::getJson(url, bearerOf(headers));
    if (!resp.ok) {
        if (err) *err = resp.error;
        return false;
    }
    if (response) *response = std::move(resp.body);
    return true;
}

}  // namespace agent::infra